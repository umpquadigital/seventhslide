#include "seventhslide/sync/member_list.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/admin_key.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/now_utc.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <variant>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

constexpr const char* k_what = "A sync member list entry";

/// Why ``j`` is not what the entry says it is, as a reason to refuse it.
struct Refusal : std::runtime_error {
    using std::runtime_error::runtime_error;
};

const json& field(const json& j, const char* name)
{
    const auto it = j.find(name);
    if (it == j.end()) {
        throw Refusal(std::string("no ") + name);
    }
    return *it;
}

/// When an entry was written, by its writer's clock; empty when it does not
/// say. Shown only, so an entry is not refused over it.
std::string time_of(const json& j)
{
    const auto it = j.find("time");
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string text_of(const json& j, const char* name)
{
    const auto& v = field(j, name);
    if (!v.is_string()) {
        throw Refusal(std::string(name) + " is not text");
    }
    return v.get<std::string>();
}

std::int64_t number_of(const json& j, const char* name)
{
    const auto& v = field(j, name);
    if (!v.is_number_integer() || v.get<std::int64_t>() < 0) {
        throw Refusal(std::string(name) + " is not a whole number");
    }
    return v.get<std::int64_t>();
}

/// The numbers of files by computer that ``name`` holds.
std::map<std::string, std::int64_t> counts_of(const json& j, const char* name)
{
    const auto& v = field(j, name);
    if (!v.is_object()) {
        throw Refusal(std::string(name) + " is not an object");
    }
    std::map<std::string, std::int64_t> out;
    for (const auto& [machine, count] : v.items()) {
        if (!is_machine_id(machine) || !count.is_number_integer() || count.get<std::int64_t>() < 0) {
            throw Refusal(std::string(name) + " holds something but computers' numbers of files");
        }
        out.emplace(machine, count.get<std::int64_t>());
    }
    return out;
}

/// How many files of ``machine`` ``counts`` has.
std::int64_t count_in(const std::map<std::string, std::int64_t>& counts, std::string_view machine)
{
    const auto it = counts.find(std::string(machine));
    return it != counts.end() ? it->second : 0;
}

crypto::PublicKey key_of(const json& j, const char* name)
{
    auto key = crypto::PublicKey::from_base64(text_of(j, name));
    if (!key) {
        throw Refusal(std::string(name) + " is not a key");
    }
    return *key;
}

Role role_of(const json& j, const char* name)
{
    const auto role = role_from_name(text_of(j, name));
    if (!role) {
        throw Refusal(std::string(name) + " is not a role");
    }
    return *role;
}

/// Throws ``std::invalid_argument`` for what ``addresses_of`` would refuse.
void check_addresses(const std::vector<std::string>& addresses)
{
    if (addresses.size() > k_most_addresses
        || !std::ranges::all_of(addresses, [](const std::string& a) { return parse_address(a).has_value(); })) {
        throw std::invalid_argument("Not addresses a computer can be reached at");
    }
}

std::vector<std::string> addresses_of(const json& j)
{
    std::vector<std::string> out;
    const auto it = j.find("addresses");
    if (it == j.end()) {
        return out;
    }
    if (!it->is_array()) {
        throw Refusal("addresses is not a list");
    }
    if (it->size() > k_most_addresses) {
        throw Refusal("too many addresses");
    }
    for (const auto& a : *it) {
        if (!a.is_string() || !parse_address(a.get<std::string>())) {
            throw Refusal("an address is not one");
        }
        out.push_back(a.get<std::string>());
    }
    return out;
}

/// The computer an entry adds: ``{"machine", "key", "name"}``.
Member computer_of(const json& j)
{
    const auto& c = field(j, "computer");
    if (!c.is_object()) {
        throw Refusal("computer is not an object");
    }
    Member m;
    m.machine = text_of(c, "machine");
    if (!is_machine_id(m.machine)) {
        throw Refusal("computer's machine id is not one");
    }
    m.key = key_of(c, "key");
    if (const auto name = c.find("name"); name != c.end()) {
        if (!name->is_string()) {
            throw Refusal("computer's name is not text");
        }
        // One it may not go by is none: a computer is not kept out by it.
        if (is_computer_name(name->get_ref<const std::string&>())) {
            m.name = name->get<std::string>();
        }
    }
    return m;
}

bool is_glyph_name(std::string_view name)
{
    return !name.empty() && name.size() <= 32 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-';
    });
}

bool is_colour(std::string_view colour)
{
    return colour.size() == 7 && colour[0] == '#' && std::ranges::all_of(colour.substr(1), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

bool is_base64(std::string_view text)
{
    return !text.empty() && text.size() <= k_largest_picture && text.size() % 4 == 0
           && std::ranges::all_of(text, [](char c) {
                  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+'
                         || c == '/' || c == '=';
              });
}

json computer_json(const Member& m)
{
    return {{"machine", m.machine}, {"key", m.key.base64()}, {"name", fit_computer_name(m.name)}};
}

/// A member list entry as the store holds it.
struct StoredEntry {
    std::string machine;
    std::int64_t sequence = 0;
    std::string text;
};

/// ``parts``, each after its length, as a machine id.
std::string id_from(std::initializer_list<std::string_view> parts)
{
    std::string text;
    for (const auto part : parts) {
        text += std::to_string(part.size()) + ":" + std::string(part);
    }
    return crypto::sha256_hex(text).substr(0, 32);
}

}  // namespace

std::string joined_id(const crypto::PublicKey& proof, const crypto::PublicKey& key)
{
    return id_from({"join", proof.bytes(), key.bytes()});
}

std::string moved_id(std::string_view from, const crypto::PublicKey& key)
{
    return id_from({"move", from, key.bytes()});
}

std::vector<std::string> ids_of(const Members& list, std::string first, const crypto::PublicKey& key)
{
    std::vector<std::string> out{std::move(first)};
    for (auto next = moved_id(out.back(), key); list.key_of(next) != nullptr; next = moved_id(next, key)) {
        out.push_back(next);
    }
    return out;
}

detail::Added detail::added_by(const Envelope& entry)
{
    const auto& b = entry.body;
    Added out{computer_of(b), {}, {}};
    const auto& [machine, key] = std::tie(out.computer.machine, out.computer.key);
    if (number_of(b, "sequence") != 1 || text_of(b, "machine") != machine) {
        throw Refusal("a computer comes in by its own first entry alone");
    }
    if (const auto* signer = entry.signed_as(k_signed_as_computer); signer == nullptr || *signer != key) {
        throw Refusal("not signed by the computer it adds");
    }
    const auto kind = text_of(b, "kind");
    if (kind == "found") {
        const auto* admin = entry.signed_as(k_signed_as_admin);
        if (admin == nullptr || *admin != key_of(b, "admin")) {
            throw Refusal("not signed by its admin key");
        }
        (void)key_of(b, "recovery");
    } else if (kind == "join") {
        out.invite = read_invite(text_of(b, "invite"));
        out.invite.secret.reset();  // an entry never holds one
        const auto& invite = out.invite.invite;
        const auto* proof = entry.signed_as(k_signed_as_invite);
        if (invite.library != text_of(b, "library") || proof == nullptr || *proof != invite.proof) {
            throw Refusal("it does not prove it holds an invite to this library");
        }
        if (machine != joined_id(invite.proof, key)) {
            throw Refusal("its machine id is not the one its invite gives it");
        }
    } else if (kind == "move") {
        out.from = text_of(b, "from");
        if (machine != moved_id(out.from, key)) {
            throw Refusal("its machine id is not the one it moves to");
        }
    } else {
        throw Refusal("it adds no computer");
    }
    return out;
}

/// An entry read and checked for shape: as the store's cache keeps it
/// (``SyncStore::MemberCache``), never changed once read, and shared by every
/// resolving of the list.
struct detail::MemberEntry {
    std::string machine;
    std::int64_t sequence = 0;
    std::string kind;
    /// The last entry of each other computer its writer had.
    std::map<std::string, std::int64_t> seen;
    Envelope envelope;
    /// Of a founding entry: its digest (``Members::founding``).
    std::string digest;
    /// Of one founding, joining or moving: the computer it adds, or why it
    /// adds none.
    std::variant<std::string, detail::Added> added;
    /// Of a join: the entry as stored, which a computer joining shows to be
    /// let in (``own_invite``).
    std::string text;
};

namespace {

using Parsed = detail::MemberEntry;
using Entries = std::vector<std::shared_ptr<const Parsed>>;

/// A set of entries, one bit for each: a list may hold tens of thousands that
/// each come after all the earlier ones.
using Bits = std::vector<std::uint64_t>;
constexpr std::size_t k_bits = 64;

Bits no_bits(std::size_t count)
{
    return Bits(count / k_bits + 1);
}
void set_bit(Bits& bits, std::size_t i)
{
    bits[i / k_bits] |= std::uint64_t{1} << (i % k_bits);
}
void clear_bit(Bits& bits, std::size_t i)
{
    bits[i / k_bits] &= ~(std::uint64_t{1} << (i % k_bits));
}

bool has_bit(const Bits& bits, std::size_t i)
{
    return ((bits[i / k_bits] >> (i % k_bits)) & 1U) != 0;
}
bool have_common(const Bits& a, const Bits& b)
{
    return std::ranges::any_of(std::views::iota(std::size_t{0}, a.size()),
                               [&](std::size_t word) { return (a[word] & b[word]) != 0; });
}
/// ``visit`` with each in ``bits``, the first first.
void each_bit(const Bits& bits, const auto& visit)
{
    for (std::size_t word = 0; word < bits.size(); ++word) {
        for (auto left = bits[word]; left != 0; left &= left - 1) {
            visit(word * k_bits + static_cast<std::size_t>(std::countr_zero(left)));
        }
    }
}

/// Where an entry is placed among the others in one resolving (``order``).
struct Placed {
    std::int64_t depth = 0;
    /// The entries before it, and itself. None while it waits.
    Bits reached;
};

bool adds_computer(const Parsed& p)
{
    return p.kind == "found" || p.kind == "join" || p.kind == "move";
}

Parsed parse(std::string_view library, const StoredEntry& entry)
{
    Parsed p;
    p.machine = entry.machine;
    p.sequence = entry.sequence;
    p.envelope = unseal(entry.text, k_what);
    const auto& b = p.envelope.body;
    if (const auto format = number_of(b, "format"); format != k_member_format) {
        throw Refusal(format > k_member_format ? "written by a newer SeventhSlide"
                                               : "written by an older SeventhSlide: the library is to be synced anew");
    }
    if (text_of(b, "library") != library) {
        throw Refusal("for another library");
    }
    if (text_of(b, "machine") != entry.machine || number_of(b, "sequence") != entry.sequence
        || entry.sequence < 1 || !is_machine_id(entry.machine)) {
        throw Refusal("not the entry its name says");
    }
    p.kind = text_of(b, "kind");
    const auto& seen = field(b, "seen");
    if (!seen.is_object()) {
        throw Refusal("seen is not an object");
    }
    for (const auto& [machine, last] : seen.items()) {
        if (!is_machine_id(machine) || !last.is_number_integer() || last.get<std::int64_t>() < 0) {
            throw Refusal("seen holds something but computers' entry numbers");
        }
        if (machine != entry.machine && last.get<std::int64_t>() > 0) {
            p.seen.emplace(machine, last.get<std::int64_t>());
        }
    }
    if (adds_computer(p)) {
        // One that adds none is refused among the others (``Facts``), and
        // holds up none of its writer's.
        try {
            p.added = detail::added_by(p.envelope);
        } catch (const std::runtime_error& ex) {
            p.added = std::string(ex.what());
        }
    }
    if (p.kind == "found") {
        p.digest = crypto::sha256_hex(entry.text);
    } else if (p.kind == "join") {
        p.text = entry.text;
    }
    return p;
}

/// Every computer's entries among ``placed``, numbered from 1 with none
/// missing: the last. A new entry has seen these; never one that waits (it
/// may wait for good, and would take the new one with it).
std::map<std::string, std::int64_t> heads_of(const Entries& parsed, const std::vector<std::size_t>& placed)
{
    std::map<std::string, std::set<std::int64_t>> numbers;
    for (const auto i : placed) {
        numbers[parsed[i]->machine].insert(parsed[i]->sequence);
    }
    std::map<std::string, std::int64_t> out;
    for (const auto& [machine, set] : numbers) {
        std::int64_t last = 0;
        while (set.contains(last + 1)) {
            ++last;
        }
        if (last > 0) {
            out.emplace(machine, last);
        }
    }
    return out;
}

/// Place each entry after everything it saw (``placed``, by entry): its
/// depth (one more than the deepest it saw) and what it reached. Those that
/// saw an entry not here (or, in a forged list, one that saw them) stay
/// unplaced: they wait. The order is by depth, then machine id, then number.
/// Each entry is placed once, when the last of what it saw is (Kahn's
/// algorithm).
std::vector<std::size_t> order(const Entries& parsed, std::vector<Placed>& placed)
{
    std::map<std::pair<std::string, std::int64_t>, std::size_t> index;
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        index.emplace(std::pair(parsed[i]->machine, parsed[i]->sequence), i);
    }
    // What each saw, by entry; and what saw each.
    std::vector<std::vector<std::size_t>> saw(parsed.size());
    std::vector<std::vector<std::size_t>> seen_by(parsed.size());
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        const auto& p = *parsed[i];
        std::vector<std::pair<std::string, std::int64_t>> before(p.seen.begin(), p.seen.end());
        if (p.sequence > 1) {
            before.emplace_back(p.machine, p.sequence - 1);
        }
        bool missing = false;
        for (const auto& b : before) {
            const auto it = index.find(b);
            if (it == index.end()) {
                missing = true;  // it waits, and so does all that saw it
                break;
            }
            saw[i].push_back(it->second);
        }
        if (missing) {
            saw[i].push_back(parsed.size());  // never placed
            continue;
        }
        for (const auto earlier : saw[i]) {
            seen_by[earlier].push_back(i);
        }
        if (saw[i].empty()) {
            ready.push_back(i);
        }
    }
    std::vector<std::size_t> left(parsed.size());
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        left[i] = saw[i].size();
    }
    placed.assign(parsed.size(), {});
    std::vector<std::size_t> out;
    while (!ready.empty()) {
        const auto i = ready.back();
        ready.pop_back();
        auto& at = placed[i];
        at.depth = 1;
        at.reached = no_bits(parsed.size());
        for (const auto earlier : saw[i]) {
            const auto& e = placed[earlier];
            at.depth = std::max(at.depth, e.depth + 1);
            std::ranges::transform(at.reached, e.reached, at.reached.begin(), std::bit_or<>());
        }
        set_bit(at.reached, i);
        out.push_back(i);
        for (const auto later : seen_by[i]) {
            if (--left[later] == 0) {
                ready.push_back(later);
            }
        }
    }
    std::ranges::sort(out, [&](std::size_t a, std::size_t b) {
        return std::tie(placed[a].depth, parsed[a]->machine, parsed[a]->sequence)
               < std::tie(placed[b].depth, parsed[b]->machine, parsed[b]->sequence);
    });
    return out;
}

/// Whether entry ``a`` came before entry ``b``: ``b``'s writer had it.
bool before(const std::vector<Placed>& placed, std::size_t a, std::size_t b)
{
    const auto& reached = placed[b].reached;
    return a != b && !reached.empty() && has_bit(reached, a);
}

/// The admin key ``p`` was signed with, or the invite of a join: none for others.
const crypto::PublicKey* admin_key_of(const Parsed& p)
{
    const auto* added = std::get_if<detail::Added>(&p.added);
    return added != nullptr && p.kind == "join" ? &added->invite.admin : p.envelope.signed_as(k_signed_as_admin);
}

/// Throws unless ``p`` holds what one of its kind says.
void check_shape(const Parsed& p)
{
    const auto& b = p.envelope.body;
    if (const auto* why = std::get_if<std::string>(&p.added); why != nullptr && adds_computer(p)) {
        throw Refusal(*why);
    }
    if (p.envelope.signed_as(k_signed_as_computer) == nullptr) {
        throw Refusal("not signed by a computer");
    }
    if (p.kind == "name") {
        if (!is_computer_name(text_of(b, "name"))) {
            throw Refusal("its name is not one a computer may go by");
        }
    } else if (p.kind == "addresses") {
        (void)addresses_of(b);
    } else if (p.kind == "leave" || p.kind == "move") {
        (void)number_of(b, "files_kept");
    } else if (p.kind == "admin") {
        (void)key_of(b, "admin");
        if (p.envelope.signed_as(k_signed_as_recovery) != nullptr) {
            (void)key_of(b, "recovery");
        } else if (b.contains("recovery")) {
            throw Refusal("a new password does not change the recovery code");
        }
    } else if (p.kind == "recovery") {
        (void)key_of(b, "recovery");
    } else if (p.kind == "role") {
        (void)text_of(b, "target");
        if (!edits(role_of(b, "role"))) {
            (void)counts_of(b, "held");
        }
    } else if (p.kind == "holds_key") {
        (void)text_of(b, "target");
        if (!field(b, "holds").is_boolean()) {
            throw Refusal("holds is not yes or no");
        }
    } else if (p.kind == "remove") {
        (void)text_of(b, "target");
        (void)counts_of(b, "held");
    } else if (p.kind == "limit") {
        (void)number_of(b, "bytes");
    } else if (p.kind == "invite") {
        (void)text_of(b, "invite");
        (void)role_of(b, "role");
        (void)text_of(b, "expires");
    } else if (p.kind == "withdraw") {
        (void)text_of(b, "invite");
    } else if (!adds_computer(p)) {
        throw Refusal("of a kind this SeventhSlide does not know: " + p.kind);
    }
}

constexpr const char* k_admin_key = "admin key";
constexpr const char* k_recovery_key = "recovery key";

/// What an entry is about, or was made with: a computer (by the first of its machine
/// ids), a computer's key, an invite.
std::string the(std::string_view kind, std::string_view which)
{
    return std::string(kind) + " " + std::string(which);
}

/// Entries, and why each is refused.
using Reasons = std::map<std::size_t, std::string>;

/// What follows from the entries alone, whatever counts: the same on every
/// computer that has them, in whichever order they came.
struct Facts {
    /// A machine id an entry gave a computer.
    struct Id {
        Members::Known computer;
        std::size_t added_by = 0;
        /// How many its computer had had before.
        std::size_t nth = 0;
    };
    std::map<std::string, Id> ids;
    /// By the first machine id of each computer, the entries that added its ids: it moved
    /// from one to the next.
    std::map<std::string, std::vector<std::size_t>> chains;
    /// The admin keys and the recovery keys given the list, each by an entry that
    /// was signed with one its writer had seen given; and by which entries.
    using Given = std::map<crypto::PublicKey, std::vector<std::size_t>>;
    Given admins;
    Given recoveries;
    /// The uses of such a recovery code, and whether the code is sure: the founding
    /// gave it, or a use of one that is. Anybody may name a code as given by them:
    /// that takes nothing from it.
    std::map<std::size_t, bool> uses;
    /// By what they are about, the entries that may change it, in order.
    std::map<std::string, std::vector<std::size_t>> about;
    /// Why others never count, by entry: those that do not hold what they should,
    /// that found, join or move and add no computer, and that are about one their
    /// writer had not seen come in.
    Reasons never;
};

/// Whether the recovery code ``giver`` gave is sure for that.
bool gives_sure(const Facts& facts, const Entries& parsed, std::size_t giver)
{
    const auto use = facts.uses.find(giver);
    return parsed[giver]->kind == "found" || (use != facts.uses.end() && use->second);
}

/// The founding, and the keys given, into ``out``. By entry, whether it was signed
/// with an admin key given (a join: its invite).
std::vector<bool> read_keys(Facts& out, const Entries& parsed, const std::vector<std::size_t>& in_order,
                            const std::vector<Placed>& at)
{
    std::vector<bool> by_password(parsed.size());
    for (const auto i : in_order) {
        if (out.never.contains(i)) {
            continue;
        }
        const auto& p = *parsed[i];
        const auto& b = p.envelope.body;
        // Those that gave the key ``i`` was signed with, of what its writer had seen.
        const auto givers = [&](const Facts::Given& given, const crypto::PublicKey* key) {
            const auto it = key != nullptr ? given.find(*key) : given.end();
            std::vector<std::size_t> seen;
            if (it != given.end()) {
                std::ranges::copy_if(it->second, std::back_inserter(seen),
                                     [&](std::size_t giver) { return before(at, giver, i); });
            }
            return seen;
        };
        const auto code_from = givers(out.recoveries, p.envelope.signed_as(k_signed_as_recovery));
        const bool founds = p.kind == "found" && out.ids.empty();
        const bool uses_code = p.kind == "admin" && !code_from.empty();
        by_password[i] = founds || (!uses_code && !givers(out.admins, admin_key_of(p)).empty());
        if (uses_code) {
            out.uses.emplace(
                i, std::ranges::any_of(code_from, [&](std::size_t giver) { return gives_sure(out, parsed, giver); }));
        }
        if (founds || uses_code || (by_password[i] && p.kind == "admin")) {
            out.admins[key_of(b, "admin")].push_back(i);
            out.about[k_admin_key].push_back(i);
        }
        if (founds || uses_code || (by_password[i] && p.kind == "recovery")) {
            out.recoveries[key_of(b, "recovery")].push_back(i);
            out.about[k_recovery_key].push_back(i);
        }
        if (founds) {
            const auto& key = std::get<detail::Added>(p.added).computer.key;
            out.ids.emplace(p.machine, Facts::Id{{key, true, {}, p.machine}, i});
        }
    }
    return by_password;
}

constexpr const char* k_not_a_member = "about a computer that is not a member";

Facts facts_of(const Entries& parsed, const std::vector<std::size_t>& in_order, const std::vector<Placed>& at)
{
    Facts out;
    for (const auto i : in_order) {
        try {
            check_shape(*parsed[i]);
        } catch (const Refusal& ex) {
            out.never.emplace(i, ex.what());
        }
    }
    const auto by_password = read_keys(out, parsed, in_order, at);
    // The moves, by what they move; the joins by one invite, a bit for each.
    std::map<std::pair<std::string, crypto::PublicKey>, std::size_t> moves;
    std::map<crypto::PublicKey, Bits> joins;
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        if (!adds_computer(p) || out.never.contains(i)) {
            continue;
        }
        const auto& added = std::get<detail::Added>(p.added);
        if (p.kind == "move") {
            moves.emplace(std::pair(added.from, added.computer.key), i);
            out.never.emplace(i, "from a machine id that is not this computer's");
        } else if (p.kind == "found") {
            if (!out.ids.contains(p.machine)) {
                out.never.emplace(i, "the library was founded already");
            }
        } else if (!by_password[i]) {
            out.never.emplace(i, "its invite was not signed by the library's admin key");
        } else {
            set_bit(joins.try_emplace(added.invite.invite.proof, no_bits(parsed.size())).first->second, i);
        }
    }
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        if (p.kind != "join" || out.never.contains(i)) {
            continue;
        }
        const auto& added = std::get<detail::Added>(p.added);
        auto had = at[i].reached;
        clear_bit(had, i);
        if (have_common(joins.at(added.invite.invite.proof), had)) {
            out.never.emplace(i, "its invite had been used already");
        } else {
            out.ids.emplace(p.machine, Facts::Id{{added.computer.key, holds_library(added.invite.invite.role),
                                                  added.invite.invite.id, p.machine},
                                                 i});
            out.about[the("key", added.computer.key.base64())].push_back(i);
        }
    }
    // Each computer's moves, one after the other.
    for (const auto& [first, id] : std::map(out.ids)) {
        auto& chain = out.chains[first];
        chain.push_back(id.added_by);
        auto now = id;
        for (auto it = moves.find(std::pair(first, now.computer.key));
             it != moves.end() && before(at, now.added_by, it->second);
             it = moves.find(std::pair(parsed[now.added_by]->machine, now.computer.key))) {
            out.never.erase(it->second);
            now.added_by = it->second;
            ++now.nth;
            chain.push_back(now.added_by);
            out.ids.emplace(parsed[now.added_by]->machine, now);
        }
    }
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        const auto& b = p.envelope.body;
        if (out.never.contains(i)) {
            continue;
        }
        if (p.kind == "remove" || p.kind == "role" || p.kind == "holds_key") {
            // Anybody can work out the id a computer is to move to: what was written
            // of it before may not come to count by the move.
            const auto id = out.ids.find(text_of(b, "target"));
            if (id == out.ids.end() || !before(at, id->second.added_by, i)) {
                out.never.emplace(i, k_not_a_member);
            } else {
                out.about[the("computer", id->second.computer.joined_as)].push_back(i);
            }
        } else if (p.kind == "leave") {
            if (const auto id = out.ids.find(p.machine); id != out.ids.end()) {
                out.about[the("computer", id->second.computer.joined_as)].push_back(i);
            }
        } else if (p.kind == "withdraw") {
            out.about[the("invite", text_of(b, "invite"))].push_back(i);
        }
    }
    return out;
}

/// The kinds of changes of authority, the strongest first.
enum class Kind { SureCode, Code, Removal, Withdrawal, Password };

/// What an entry was made with, by which a change of authority may end it, and
/// what it ends, being one.
struct Authority {
    std::vector<std::string> made_with;
    std::vector<std::string> ends;
    /// Of one that ends something.
    Kind kind = Kind::Password;
};

/// Why ``v`` is refused, cancelled by ``e``.
std::string cancelled_why(const Authority& e, const Authority& v)
{
    if (e.kind == Kind::Removal) {
        return "written apart from its computer's removal";
    }
    if (e.kind == Kind::Withdrawal) {
        return "its invite was withdrawn";
    }
    return std::ranges::find(v.made_with, k_admin_key) != v.made_with.end()
               ? "made with an admin key replaced meanwhile (the password was changed)"
               : "made with a recovery key replaced meanwhile";
}

Authority authority_of(const Entries& parsed, const Facts& facts, std::size_t i)
{
    const auto& p = *parsed[i];
    const auto& b = p.envelope.body;
    Authority out;
    const auto computer = [&](const std::string& machine) {
        return the("computer", facts.ids.at(machine).computer.joined_as);
    };
    if (p.kind == "found" || facts.never.contains(i) || !facts.ids.contains(p.machine)) {
        return out;
    }
    out.made_with = {computer(p.machine)};
    if (const auto use = facts.uses.find(i); use != facts.uses.end()) {
        out.made_with.emplace_back(k_recovery_key);
        out.ends = {k_admin_key, k_recovery_key};
        out.kind = use->second ? Kind::SureCode : Kind::Code;
        return out;
    }
    if (admin_key_of(p) == nullptr) {
        return out;
    }
    out.made_with.emplace_back(k_admin_key);
    if (p.kind == "join") {
        out.made_with.push_back(the("invite", std::get<detail::Added>(p.added).invite.invite.id));
    } else if (p.kind == "remove") {
        out.ends = {computer(text_of(b, "target"))};
        out.kind = Kind::Removal;
    } else if (p.kind == "admin") {
        out.ends = {k_admin_key};
        out.kind = Kind::Password;
    } else if (p.kind == "withdraw") {
        out.ends = {the("invite", text_of(b, "invite"))};
        out.kind = Kind::Withdrawal;
    }
    return out;
}

/// The changes of authority among the entries, and what each cancels if it counts:
/// what was made apart from it with what it ends.
struct Changes {
    /// By entry.
    std::vector<Authority> authorities;
    /// The entry of each change, the stronger first.
    std::vector<std::size_t> entries;
    /// By entry, which change it is, if one.
    std::vector<std::optional<std::size_t>> nth;
    /// By entry, the changes that cancel it, of those taken so far (``are_apart``).
    std::vector<Bits> cancelled_by;

    /// Whether ``i``, which counts by the list its writer had, does where the changes
    /// ``stand``.
    [[nodiscard]] bool counts(std::size_t i, const Bits& stand) const
    {
        const auto change = nth[i];
        return change ? has_bit(stand, *change) : !have_common(cancelled_by[i], stand);
    }

    /// Whether ``e`` ends what ``v`` was made with, and is of no weaker kind.
    [[nodiscard]] bool may_cancel(std::size_t e, std::size_t v) const
    {
        const auto& ends = authorities[e].ends;
        return authorities[v].kind >= authorities[e].kind
               && std::ranges::any_of(authorities[v].made_with, [&](const std::string& with) {
                      return std::ranges::find(ends, with) != ends.end();
                  });
    }

    /// ``a`` and ``b`` were made apart, though ``b``'s writer may have ``seen`` ``a``: the
    /// one that may cancel the other does, the stronger where each may. A removal cancels
    /// none that its writer had seen.
    void are_apart(std::size_t a, std::size_t b, bool seen)
    {
        const bool removals = authorities[a].kind == Kind::Removal && authorities[b].kind == Kind::Removal;
        const auto of_a = may_cancel(a, b) ? nth[a] : std::nullopt;
        const auto of_b = may_cancel(b, a) && !(seen && removals) ? nth[b] : std::nullopt;
        if (of_a && (!of_b || *of_a < *of_b)) {
            set_bit(cancelled_by[b], *of_a);
        } else if (of_b) {
            set_bit(cancelled_by[a], *of_b);
        }
    }
};

/// The changes among the entries, none known to be apart from another yet.
Changes changes_among(const Entries& parsed, const std::vector<std::size_t>& in_order, const Facts& facts)
{
    Changes out;
    out.authorities.resize(parsed.size());
    out.nth.resize(parsed.size());
    for (const auto i : in_order) {
        out.authorities[i] = authority_of(parsed, facts, i);
        if (!out.authorities[i].ends.empty()) {
            out.entries.push_back(i);
        }
    }
    // By the id its computer joined under, as anybody may move on to a lower one; of one
    // computer's the later.
    std::ranges::reverse(out.entries);
    std::ranges::stable_sort(out.entries, {}, [&](std::size_t i) {
        return std::tie(out.authorities[i].kind, facts.ids.at(parsed[i]->machine).computer.joined_as);
    });
    out.cancelled_by.assign(parsed.size(), no_bits(out.entries.size()));
    for (std::size_t k = 0; k < out.entries.size(); ++k) {
        out.nth[out.entries[k]] = k;
    }
    return out;
}

/// The weakest of the ring to break. Of removals ``open``, each of which another of them
/// cancels, those are in a ring from which going on to the strongest that cancels each leads
/// back; the ring of the strongest of these is broken first.
///
/// A removal whose writer had seen every other cancels none, so it is in no ring and on no
/// way to one: the rest goes as it did without it.
std::size_t weakest_of_a_ring(const Changes& changes, const Bits& open)
{
    const auto canceller = [&](std::size_t k) {
        const auto& by = changes.cancelled_by[changes.entries[k]];
        k = 0;
        while (!has_bit(by, k) || !has_bit(open, k)) {
            ++k;
        }
        return k;
    };
    for (std::size_t first = 0;; ++first) {
        if (!has_bit(open, first)) {
            continue;
        }
        auto left = open;
        auto weakest = first;
        auto k = first;
        for (; has_bit(left, k); k = canceller(k)) {
            clear_bit(left, k);
            weakest = std::max(weakest, k);
        }
        if (k == first) {
            return weakest;
        }
    }
}

/// Which of the changes ``open`` stand: those that none which stands cancels.
///
/// Once through, the strongest first, decides all but removals and what waits for one:
/// none cancels one of a stronger kind, and of two uses or two passwords made apart each
/// may cancel the other, so the stronger does. Of removals each waits for those that
/// cancel it; where they wait for each other in a ring, the weakest of it is refused.
Bits standing(const Changes& changes, Bits open)
{
    auto stand = no_bits(changes.entries.size());
    while (std::ranges::any_of(open, std::identity())) {
        const auto were_open = open;
        each_bit(were_open, [&](std::size_t k) {
            const auto& by = changes.cancelled_by[changes.entries[k]];
            if (have_common(by, stand)) {
                clear_bit(open, k);
            } else if (!have_common(by, open)) {
                clear_bit(open, k);
                set_bit(stand, k);
            }
        });
        if (open == were_open) {
            clear_bit(open, weakest_of_a_ring(changes, open));
        }
    }
    return stand;
}

/// What is known of the entries whatever counts, and their changes of authority, which
/// ``Resolver::resolve`` completes.
struct Basis {
    const Entries& parsed;
    std::vector<Placed> at;
    std::vector<std::size_t> in_order;
    Facts facts;
    Changes changes;

    explicit Basis(const Entries& entries)
        : parsed(entries), in_order(order(entries, at)), facts(facts_of(entries, in_order, at)),
          changes(changes_among(entries, in_order, facts))
    {
    }
};

/// The list the writer of an entry had: what counts of the entries it had seen. It
/// is asked only for what says whether that entry may be written.
class ListHad {
public:
    /// ``i``'s writer. ``passed``: the entries that count by the lists their own
    /// writers had. ``stand``: the changes that stand among those it had seen.
    ListHad(const Basis& basis, const Bits& passed, const Bits& stand, std::size_t i)
        : basis_(basis), facts_(basis.facts), passed_(passed), stand_(stand), i_(i)
    {
    }

    /// Throws unless its writer could write ``i`` by it.
    void check() const
    {
        const auto& p = *basis_.parsed[i_];
        if (p.kind == "found") {
            return;
        }
        if (p.kind == "join") {
            const auto& invite = std::get<detail::Added>(p.added).invite;
            check_key(k_admin_key, &invite.admin, "its invite was not signed by the library's admin key");
            if (last(the("invite", invite.invite.id), [](const Parsed&) { return true; }) != nullptr) {
                throw Refusal("its invite had been withdrawn");
            }
            return;
        }
        if (p.kind == "move") {
            const auto& from = std::get<detail::Added>(p.added).from;
            const auto had = ids_had(from);
            if (facts_.ids.at(from).nth >= had) {
                throw Refusal("from a machine id that is not a member");
            }
            if (off(from, had)) {
                throw Refusal("from a machine id off the list");
            }
            if (!facts_.ids.at(from).computer.holds_library) {
                throw Refusal("a signage machine holds no library to be apart in");
            }
            return;
        }
        check_writer(p);
        if (p.kind != "name" && p.kind != "addresses" && p.kind != "leave") {
            check_admin_work(p);
        }
    }

private:
    void check_writer(const Parsed& p) const
    {
        const auto id = facts_.ids.find(p.machine);
        const auto had = id != facts_.ids.end() ? ids_had(p.machine) : 0;
        if (had == 0 || id->second.nth >= had) {
            throw Refusal("written by a computer that is not a member");
        }
        if (id->second.computer.key != *p.envelope.signed_as(k_signed_as_computer)) {
            throw Refusal("signed with a key that is not that computer's");
        }
        if (off(p.machine, had)) {
            throw Refusal("written by a computer that had been removed");
        }
    }

    void check_admin_work(const Parsed& p) const
    {
        const auto& b = p.envelope.body;
        if (!held_admin_key(p.machine)) {
            // A viewer given the admin key does admin work there: the admin
            // signature is what counts for that. A signage machine holds none,
            // so does none, whatever signs it.
            throw Refusal("written by a computer that may not");
        }
        if (const auto* code = p.envelope.signed_as(k_signed_as_recovery); code != nullptr && p.kind == "admin") {
            check_key(k_recovery_key, code, "not signed by the library's recovery key");
            return;
        }
        check_key(k_admin_key, p.envelope.signed_as(k_signed_as_admin), "not signed by the library's admin key");
        if (p.kind != "role" && p.kind != "holds_key") {
            return;
        }
        // It counts for whichever machine id the computer has moved on to.
        const auto& target = facts_.ids.at(text_of(b, "target")).computer;
        const auto had = ids_had(target.joined_as);
        if (had == 0 || off(basis_.parsed[facts_.chains.at(target.joined_as)[had - 1]]->machine, had)) {
            throw Refusal(k_not_a_member);
        }
        if (p.kind == "role" && holds_library(role_of(b, "role")) != target.holds_library) {
            throw Refusal("a signage machine is one for good, and no computer becomes one");
        }
        if (p.kind == "holds_key" && b.at("holds").get<bool>() && !target.holds_library) {
            throw Refusal("a signage machine holds no admin key");
        }
    }

    /// Whether ``e`` counts there.
    [[nodiscard]] bool counts(std::size_t e) const
    {
        return before(basis_.at, e, i_) && has_bit(passed_, e) && basis_.changes.counts(e, stand_);
    }

    /// The last that counts there of the entries about ``what`` that are ``wanted``.
    [[nodiscard]] const Parsed* last(const std::string& what, const auto& wanted) const
    {
        const auto about = facts_.about.find(what);
        if (about != facts_.about.end()) {
            for (const auto e : std::views::reverse(about->second)) {
                if (counts(e) && wanted(*basis_.parsed[e])) {
                    return basis_.parsed[e].get();
                }
            }
        }
        return nullptr;
    }

    /// Throws ``why`` unless ``key`` is the ``which`` of the list.
    void check_key(const char* which, const crypto::PublicKey* key, const char* why) const
    {
        const auto* gave = last(which, [](const Parsed&) { return true; });
        if (gave == nullptr) {
            throw Refusal("before the library was founded");
        }
        if (key == nullptr || *key != key_of(gave->envelope.body, which == k_admin_key ? "admin" : "recovery")) {
            throw Refusal(why);
        }
    }

    /// How many machine ids the computer with ``machine`` had had, one after the other.
    [[nodiscard]] std::size_t ids_had(const std::string& machine) const
    {
        const auto& chain = facts_.chains.at(facts_.ids.at(machine).computer.joined_as);
        const auto end = std::ranges::find_if_not(chain, [&](std::size_t added) { return counts(added); });
        return static_cast<std::size_t>(end - chain.begin());
    }

    /// Whether ``machine``, which had been on the list, was off it, its computer having
    /// had ``had`` ids: by what takes it off in ``ListMade`` (``leave``, ``remove``,
    /// ``move``, ``join``).
    [[nodiscard]] bool off(const std::string& machine, std::size_t had) const
    {
        const auto& id = facts_.ids.at(machine);
        const auto& first = id.computer.joined_as;
        // By a move on from it, or by a removal or a leave: one under a later id had seen
        // that move.
        if (had > id.nth + 1) {
            return true;
        }
        const auto took_off = [](const Parsed& p) { return p.kind == "remove" || p.kind == "leave"; };
        if (last(the("computer", first), took_off) != nullptr) {
            return true;
        }
        const auto joins = facts_.about.find(the("key", id.computer.key.base64()));
        return joins != facts_.about.end() && std::ranges::any_of(joins->second, [&](std::size_t join) {
                   return counts(join) && took_place_of(join, machine);
               });
    }

    /// Whether ``join``, a join again by its computer, took ``machine`` off the list:
    /// both it and its invite had seen that id, or the last it had seen before that.
    [[nodiscard]] bool took_place_of(std::size_t join, const std::string& machine) const
    {
        const auto& seen = std::get<detail::Added>(basis_.parsed[join]->added).invite.invite.seen;
        const auto& id = facts_.ids.at(machine);
        bool took = false;
        for (const auto added : facts_.chains.at(id.computer.joined_as) | std::views::take(id.nth + 1)) {
            took = before(basis_.at, added, join) ? seen.contains(basis_.parsed[added]->machine) : took;
        }
        return took;
    }

    /// Whether the computer with ``machine`` held the admin key: it was an editor, or a
    /// viewer given it since it was last made one.
    [[nodiscard]] bool held_admin_key(const std::string& machine) const
    {
        const auto& first = facts_.ids.at(machine).computer.joined_as;
        const auto* said = last(the("computer", first),
                                [](const Parsed& p) { return p.kind == "role" || p.kind == "holds_key"; });
        if (said != nullptr && said->kind == "holds_key" && said->envelope.body.at("holds").get<bool>()) {
            return true;
        }
        const auto* role = last(the("computer", first), [](const Parsed& p) { return p.kind == "role"; });
        if (role != nullptr) {
            return edits(role_of(role->envelope.body, "role"));
        }
        const auto& came = *basis_.parsed[facts_.ids.at(first).added_by];
        return came.kind == "found" || edits(std::get<detail::Added>(came.added).invite.invite.role);
    }

    const Basis& basis_;
    const Facts& facts_;
    const Bits& passed_;
    const Bits& stand_;
    std::size_t i_;
};

/// The list that the entries that count come to, each taken in order. What they may do
/// is settled: each has its effect where there is something to have it on.
class ListMade {
public:
    /// By machine id, the entries that make it an editor and were cancelled: some
    /// computer may have counted them once, and the one it names have gone by them.
    using Promotions = std::map<std::string, std::vector<std::size_t>>;

    ListMade(Members& out, const Basis& basis, const Promotions& cancelled)
        : out_(out), parsed_(basis.parsed), at_(basis.at), facts_(basis.facts), cancelled_(cancelled)
    {
    }

    /// Whether ``i`` had an effect: it has none if the computer it is about is not on
    /// the list, its join cancelled.
    bool take(std::size_t i)
    {
        const auto& kind = parsed_[i]->kind;
        if (kind == "found") {
            found(i);
        } else if (kind == "join") {
            join(i);
        } else if (kind == "move") {
            return move(i);
        } else if (kind == "name" || kind == "addresses" || kind == "leave") {
            return speak_for_itself(i);
        } else if (kind == "role" || kind == "holds_key") {
            return change_member(i);
        } else {
            do_admin_work(i);
        }
        return true;
    }

private:
    [[nodiscard]] bool before(std::size_t a, std::size_t b) const { return sync::before(at_, a, b); }

    void found(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        auto founder = std::get<detail::Added>(p.added).computer;
        out_.admin = key_of(b, "admin");
        out_.recovery = key_of(b, "recovery");
        out_.founding = p.digest;
        founder.has_edited = true;
        founder.joined = time_of(b);
        founder.founded = true;
        add(std::move(founder), i);
    }

    /// What a computer says of itself: no password, as it can only ever be itself.
    bool speak_for_itself(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        const auto it = out_.members.find(p.machine);
        if (it == out_.members.end()) {
            return false;
        }
        auto& self = it->second;
        if (p.kind == "name") {
            // Its later names come after, each with its picture.
            self.name = text_of(b, "name");
            const auto picture = b.find("picture");
            self.picture = picture != b.end() ? picture_from_json(*picture) : Picture{};
        } else if (p.kind == "addresses") {
            self.addresses = addresses_of(b);
        } else {
            leave(self, i);
        }
        return true;
    }

    /// A computer takes itself off the list. What it wrote so far counts. Those it
    /// moved on to from there go with it: else whoever left could come back by a
    /// move as if before. What was written there counts all the same.
    void leave(Member& self, std::size_t i)
    {
        self.files_kept = kept_leaving(self, number_of(parsed_[i]->envelope.body, "files_kept"));
        in_doubt_.erase(self.machine);
        const auto& ids = chains_.at(self.joined_as);
        for (auto id = std::ranges::find(ids, self.machine); id != ids.end(); ++id) {
            if (auto& gone = take_off(*id, i); &gone != &self) {
                gone.files_kept = 0;
            }
        }
    }

    void do_admin_work(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        if (p.kind == "admin") {
            out_.admin = key_of(b, "admin");
            if (facts_.uses.contains(i)) {  // the code is spent
                out_.recovery = key_of(b, "recovery");
            }
            out_.invites.clear();  // signed with the key it ended, they admit no one
        } else if (p.kind == "recovery") {
            out_.recovery = key_of(b, "recovery");
        } else if (p.kind == "remove") {
            remove(i);
        } else if (p.kind == "limit") {
            out_.size_limit = number_of(b, "bytes");
        } else if (p.kind == "invite") {
            InviteMade made{text_of(b, "invite"), role_of(b, "role"), text_of(b, "expires"), p.machine};
            if (!out_.invites_used.contains(made.id) && !out_.invites_withdrawn.contains(made.id)) {
                out_.invites.insert_or_assign(made.id, std::move(made));
            }
        } else if (p.kind == "withdraw") {
            auto id = text_of(b, "invite");
            out_.invites.erase(id);
            out_.invites_withdrawn.insert(std::move(id));
        }
    }

    /// A role, or the admin key given or taken: for the member its computer is now,
    /// whichever machine id it was named by, as what an admin did to a computer holds
    /// wherever it carries on.
    bool change_member(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        auto* target = member_now(text_of(b, "target"));
        if (target == nullptr) {
            return false;
        }
        if (p.kind == "holds_key") {
            target->holds_admin_key = b.at("holds").get<bool>();
            return true;
        }
        target->role = role_of(b, "role");
        if (!edits(target->role)) {
            target->holds_admin_key = false;  // given again, if wanted
            limit(*target, i);
            return true;
        }
        // All its files count by this if it was never an editor: what it
        // wrote as a viewer nobody dropped. One that was may have had some
        // dropped everywhere: it moves first (``Member::to_move``). One off
        // the list meanwhile counts what it did when it went.
        if (!target->removed && !target->has_edited && target->machine == target->joined_as) {
            if (promoted_before(target->machine, i)) {
                in_doubt_.emplace(target->machine, i);
            } else {
                target->files_kept = k_all_files;
            }
        }
        target->has_edited = true;
        return true;
    }

    /// It counts whether or not its computer is on the list: an earlier removal,
    /// or a join, may come to count or not by what others wrote, and this ends the
    /// computer's say either way. Each holds its files to what that admin had, also of one
    /// that had left the list by its own word.
    void remove(std::size_t i)
    {
        if (auto* target = member_now(text_of(parsed_[i]->envelope.body, "target")); target != nullptr) {
            take_off(target->machine, i);
            limit(*target, i);
        }
    }

    /// The first machine id of the computer with ``machine``.
    [[nodiscard]] const std::string& first_of(const std::string& machine) const
    {
        return facts_.ids.at(machine).computer.joined_as;
    }
    /// ``i`` takes ``machine`` off the list.
    Member& take_off(const std::string& machine, std::size_t i)
    {
        off_by_[machine].push_back(i);
        auto& member = out_.members.at(machine);
        member.removed = true;
        return member;
    }
    /// Whether ``i`` had seen ``machine`` taken off the list.
    [[nodiscard]] bool gone_for(const std::string& machine, std::size_t i) const
    {
        const auto off = off_by_.find(machine);
        return off != off_by_.end()
               && std::ranges::any_of(off->second, [&](std::size_t earlier) { return before(earlier, i); });
    }

    /// The member that the computer with ``machine`` is under the last of its
    /// machine ids; none when it is not on the list under any.
    [[nodiscard]] Member* member_now(const std::string& machine)
    {
        const auto ids = chains_.find(first_of(machine));
        return ids != chains_.end() ? &out_.members.at(ids->second.back()) : nullptr;
    }

    /// ``member`` is a member from now on, by ``i``, under the last of its
    /// machine ids.
    void add(Member member, std::size_t i)
    {
        const auto machine = member.machine;
        member.joined_as = first_of(machine);
        chains_[member.joined_as].push_back(machine);
        ids_[member.key].emplace_back(machine, i);
        out_.members.emplace(machine, std::move(member));
    }

    /// Whether an entry that was cancelled made ``machine`` an editor, not having seen
    /// ``i``, which does.
    [[nodiscard]] bool promoted_before(const std::string& machine, std::size_t i) const
    {
        const auto it = cancelled_.find(machine);
        return it != cancelled_.end()
               && std::ranges::any_of(it->second, [&](std::size_t other) { return !before(i, other); });
    }

    /// How many files of ``self`` count once its computer takes it off the
    /// list, keeping ``kept``: its word as an editor on the list, never more
    /// than before from any other.
    [[nodiscard]] static std::int64_t kept_leaving(const Member& self, std::int64_t kept)
    {
        return !self.removed && edits(self.role) ? kept : std::min(self.files_kept, kept);
    }

    /// No more than ``files`` of the member with ``machine`` count from now on: so
    /// many its admin had, who knew of the entry ``editor`` if ``knew`` says so of
    /// it. Of an editor whose files are in doubt, so many do.
    void hold(const std::string& machine, std::int64_t files, const auto& knew)
    {
        auto& files_kept = out_.members.at(machine).files_kept;
        const auto doubt = in_doubt_.extract(machine);
        files_kept = !doubt.empty() && knew(doubt.mapped()) ? files : std::min(files_kept, files);
    }

    /// What ``i``, an admin's entry about ``target``, applied to it, holds the
    /// counts it had seen to: what the admin's computer had (``held``).
    void limit(const Member& target, std::size_t i)
    {
        Members::Limit out;
        out.held = counts_of(parsed_[i]->envelope.body, "held");
        const auto& ids = chains_.at(target.joined_as);
        out.about.insert(ids.begin(), ids.end());
        for (const auto& machine : out.about) {
            hold(machine, count_in(out.held, machine), [&](std::size_t editor) { return before(editor, i); });
        }
        for (const auto& [machine, member] : out_.members) {
            if (!member.removed && edits(member.role)) {
                out.editors.insert(machine);
            } else if (const auto counted = out_.counted(machine); counted > 0) {
                out.counted.emplace(machine, counted);
            }
        }
        out_.limits.push_back(std::make_shared<const Members::Limit>(std::move(out)));
    }

    /// A computer carries on in the library under the machine id it moves to,
    /// in the place of its own on the list (``MemberLog::move``): with its
    /// role, name, picture, addresses and admin key, and the one it left off
    /// the list, what it wrote counting as for a leave. Its key is all the
    /// say it needs, as for a leave. Where something it had not seen took the
    /// one it left off the list, this one is off it from the start: what is
    /// written here counts as there. A removal cancels it.
    bool move(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& from = std::get<detail::Added>(p.added).from;
        const auto it = out_.members.find(from);
        if (it == out_.members.end()) {
            return false;
        }
        auto& left = it->second;
        auto moved = left;
        moved.machine = p.machine;
        moved.files_kept = edits(moved.role) && !moved.removed ? k_all_files : 0;
        left.files_kept = kept_leaving(left, number_of(p.envelope.body, "files_kept"));
        in_doubt_.erase(from);
        if (moved.removed) {
            off_by_[p.machine] = off_by_.at(from);
        }
        take_off(from, i);
        add(std::move(moved), i);
        return true;
    }

    /// A computer joining under a new machine id leaves those of its ids on
    /// the list that it and its invite saw join (``ListHad::took_place_of``).
    void join(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& added = std::get<detail::Added>(p.added);
        const auto& invite = added.invite.invite;
        auto joiner = added.computer;
        joiner.role = invite.role;
        joiner.invite = invite.id;
        // The ids of its computer it and its invite saw join: it leaves those on
        // the list, and of each keeps the change files the invite's maker had
        // (and any others built on), as it does where a leave or a removal it
        // had not seen took one off first. With one go those moved on to from it
        // that it had not seen. Any other stays beside it.
        std::set<std::string> gone;
        for (const auto& [machine, added_it] : ids_[joiner.key]) {
            const auto& from = std::get<detail::Added>(parsed_[added_it]->added).from;
            if (before(added_it, i) ? !invite.seen.contains(machine) : !gone.contains(from)) {
                continue;
            }
            gone.insert(machine);
            if (!gone_for(machine, i)) {
                take_off(machine, i);
                hold(machine, count_in(invite.files, machine), [&](std::size_t editor) {
                    const auto& made = *parsed_[editor];
                    return count_in(invite.seen, made.machine) >= made.sequence;
                });
            }
        }
        // A viewer or a signage machine from the start has no change files
        // that count.
        joiner.files_kept = edits(joiner.role) ? k_all_files : 0;
        joiner.has_edited = edits(joiner.role);
        joiner.joined = time_of(p.envelope.body);
        add(std::move(joiner), i);
        out_.invites_used.insert(invite.id);
        out_.invites.erase(invite.id);
    }

    Members& out_;
    const Entries& parsed_;
    const std::vector<Placed>& at_;
    const Facts& facts_;
    const Promotions& cancelled_;
    /// By machine id, the entries that took it off the list: its leave, the
    /// removals, its computer's move or join under another.
    std::map<std::string, std::vector<std::size_t>> off_by_;
    /// By a computer's first machine id, those it has had, one after the other.
    std::map<std::string, std::vector<std::string>> chains_;
    /// The machine ids each key is on the list under, or was, and by which entry.
    std::map<crypto::PublicKey, std::vector<std::pair<std::string, std::size_t>>> ids_;
    /// By machine id, the entry that made an editor of a computer another entry,
    /// since cancelled, may have made one before: none of its files count by
    /// that, until who knew it an editor says how many (``hold``).
    std::map<std::string, std::size_t> in_doubt_;
};

}  // namespace

json picture_to_json(const Picture& picture)
{
    if (!picture.image.empty()) {
        return {{"image", picture.image}};
    }
    return {{"glyph", picture.glyph}, {"colour", picture.colour}};
}

Picture picture_from_json(const json& j)
{
    if (!j.is_object()) {
        return {};
    }
    const auto text = [&](const char* name) {
        const auto it = j.find(name);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    if (auto image = text("image"); is_base64(image)) {
        return {{}, {}, std::move(image)};
    }
    auto glyph = text("glyph");
    auto colour = text("colour");
    if (is_glyph_name(glyph) && is_colour(colour)) {
        return {std::move(glyph), std::move(colour), {}};
    }
    return {};
}

std::optional<HostPort> parse_address(std::string_view address)
{
    std::string_view host;
    std::string_view port;
    if (address.starts_with('[')) {
        // [::1]:8766
        const auto close = address.find(']');
        if (close == std::string_view::npos || close + 1 >= address.size()
            || address[close + 1] != ':') {
            return std::nullopt;
        }
        host = address.substr(1, close - 1);
        port = address.substr(close + 2);
    } else {
        const auto colon = address.rfind(':');
        if (colon == std::string_view::npos || address.find(':') != colon) {
            return std::nullopt;
        }
        host = address.substr(0, colon);
        port = address.substr(colon + 1);
    }
    unsigned value = 0;
    const auto [at, ec] = std::from_chars(port.data(), port.data() + port.size(), value);
    if (host.empty() || ec != std::errc{} || at != port.data() + port.size() || value == 0
        || value > 65535) {
        return std::nullopt;
    }
    return HostPort{std::string(host), static_cast<std::uint16_t>(value)};
}

std::string_view role_name(Role role)
{
    switch (role) {
    case Role::Editor:
        return "editor";
    case Role::Viewer:
        return "viewer";
    case Role::Signage:
        return "signage";
    }
    return "editor";
}

std::optional<Role> role_from_name(std::string_view name)
{
    for (const auto role : {Role::Editor, Role::Viewer, Role::Signage}) {
        if (name == role_name(role)) {
            return role;
        }
    }
    return std::nullopt;
}

bool may_hold_admin_key(Role role)
{
    switch (role) {
    case Role::Editor:
    case Role::Viewer:
        return true;
    case Role::Signage:
        return false;
    }
    return false;
}

bool edits(Role role)
{
    switch (role) {
    case Role::Editor:
        return true;
    case Role::Viewer:
    case Role::Signage:
        return false;
    }
    return false;
}

bool writes_snapshots(Role role)
{
    switch (role) {
    case Role::Editor:
        return true;
    case Role::Viewer:
    case Role::Signage:
        return false;
    }
    return false;
}

bool holds_library(Role role)
{
    switch (role) {
    case Role::Editor:
    case Role::Viewer:
        return true;
    case Role::Signage:
        return false;
    }
    return false;
}

bool may_send_to_signage(Role role)
{
    switch (role) {
    case Role::Editor:
        return true;
    case Role::Viewer:
    case Role::Signage:
        return false;
    }
    return false;
}

bool role_may_change(Role from, Role to)
{
    return holds_library(from) && holds_library(to);
}

bool Member::has_admin_key() const
{
    if (removed) {
        return false;
    }
    switch (role) {
    case Role::Editor:
        return true;
    case Role::Viewer:
        return holds_admin_key;
    case Role::Signage:
        return false;
    }
    return false;
}

bool Member::to_move() const
{
    return !removed && edits(role) && files_kept != k_all_files;
}

const Member* Members::find(std::string_view machine) const
{
    const auto it = members.find(std::string(machine));
    return it == members.end() ? nullptr : &it->second;
}

std::int64_t Members::counted(std::string_view machine) const
{
    const auto* m = find(machine);
    return m != nullptr && sync::holds_library(m->role) ? m->files_kept : 0;
}

bool Members::may_have_written(std::string_view machine, std::int64_t sequence) const
{
    return sequence <= counted(machine);
}

std::int64_t Members::claimed(std::string_view about, std::string_view by, std::int64_t at,
                              std::int64_t count) const
{
    const std::string of(about);
    const std::string writer(by);
    for (const auto& limit : limits) {
        const bool seen = at <= count_in(limit->held, by);
        const bool cut = limit->about.contains(of)
                             ? seen || (!limit->editors.contains(writer) && at <= count_in(limit->counted, by))
                             : seen && limit->about.contains(writer) && !limit->editors.contains(of);
        if (cut) {
            count = std::min(count, count_in(limit->held, about));
        }
    }
    return count;
}

std::vector<const Member*> Members::on_list(const crypto::PublicKey& key) const
{
    std::vector<const Member*> out;
    for (const auto& [machine, member] : members) {
        if (!member.removed && member.key == key) {
            out.push_back(&member);
        }
    }
    return out;
}

bool Members::earlier_entry(const Member& member) const
{
    // When each joined, by its computer's own clock: the same clock for both.
    return !member.removed && std::ranges::any_of(on_list(member.key), [&](const Member* other) {
               return std::tie(member.joined, member.machine) < std::tie(other->joined, other->machine);
           });
}

bool Members::turned_away(std::string_view machine) const
{
    if (const auto* m = find(machine)) {
        return m->removed;
    }
    return std::ranges::any_of(refused, [&](const Refused& r) { return r.machine == machine; });
}

const crypto::PublicKey* Members::key_of(std::string_view machine) const
{
    if (const auto* m = find(machine)) {
        return &m->key;
    }
    const auto it = never_on.find(std::string(machine));
    return it != never_on.end() ? &it->second.key : nullptr;
}

bool Members::may_write(std::string_view machine) const
{
    const auto* m = find(machine);
    return m != nullptr && !m->removed && writes_snapshots(m->role);
}

bool Members::holds_library(std::string_view machine) const
{
    if (const auto* m = find(machine)) {
        return sync::holds_library(m->role);
    }
    const auto it = never_on.find(std::string(machine));
    return it != never_on.end() && it->second.holds_library;
}

json Invite::to_json() const
{
    json list = json::array();
    for (const auto& s : through) {
        list.push_back({{"machine", s.machine}, {"key", s.key.base64()}, {"addresses", s.addresses}});
    }
    json out{{"library", library},
             {"role", std::string(role_name(role))},
             {"expires", expires},
             {"id", id},
             {"through", std::move(list)},
             {"seen", seen},
             {"files", files},
             {"name", name},
             {"proof", proof.base64()},
             {"founding", founding}};
    if (from) {
        out["from"] = {{"machine", from->machine}, {"key", from->key.base64()}, {"addresses", from->addresses}};
    }
    return out;
}

Invite Invite::from_json(const json& j)
{
    try {
        if (!j.is_object()) {
            throw Refusal("not an object");
        }
        Invite out;
        out.library = text_of(j, "library");
        out.role = role_of(j, "role");
        out.expires = text_of(j, "expires");
        out.id = text_of(j, "id");
        const auto& through = field(j, "through");
        if (!through.is_array()) {
            throw Refusal("through is not a list");
        }
        for (const auto& s : through) {
            if (!s.is_object()) {
                throw Refusal("a computer to join through is not an object");
            }
            out.through.push_back({text_of(s, "machine"), key_of(s, "key"), addresses_of(s)});
            if (!is_machine_id(out.through.back().machine)) {
                throw Refusal("a computer to join through is not a computer");
            }
        }
        const auto& seen = field(j, "seen");
        if (!seen.is_object()) {
            throw Refusal("seen is not an object");
        }
        for (const auto& [machine, last] : seen.items()) {
            if (!is_machine_id(machine) || !last.is_number_integer() || last.get<std::int64_t>() < 1) {
                throw Refusal("seen holds something but computers' entry numbers");
            }
            out.seen.emplace(machine, last.get<std::int64_t>());
        }
        out.files = counts_of(j, "files");
        if (const auto name = j.find("name"); name != j.end()) {
            if (!name->is_string()) {
                throw Refusal("name is not text");
            }
            out.name = name->get<std::string>();
        }
        if (const auto from = j.find("from"); from != j.end()) {
            if (!from->is_object()) {
                throw Refusal("from is not an object");
            }
            out.from = ComputerAddress{text_of(*from, "machine"), key_of(*from, "key"), addresses_of(*from)};
            if (!is_machine_id(out.from->machine)) {
                throw Refusal("from is not a computer");
            }
        }
        out.proof = key_of(j, "proof");
        out.founding = text_of(j, "founding");
        if (!is_fingerprint(out.founding)) {
            throw Refusal("founding is not a digest");
        }
        return out;
    } catch (const Refusal& ex) {
        throw std::invalid_argument(std::string("An invite could not be read (") + ex.what() + ")");
    } catch (const json::exception& ex) {
        throw std::invalid_argument(std::string("An invite could not be read (") + ex.what() + ")");
    }
}

std::string invite_code(Invite invite, const crypto::SigningKey& admin)
{
    const auto secret = crypto::SigningKey::generate();
    invite.proof = secret.public_key();
    const json code{{"invite", seal(invite.to_json(), {{k_signed_as_admin, &admin}})},
                    {"secret", crypto::to_base64(secret.seed())}};
    return crypto::to_base64(code.dump());
}

SignedInvite read_invite(std::string_view code)
{
    // The join entry carries the signed invite as it is; a person pastes it
    // as base64.
    std::string text(code);
    if (!text.starts_with('{')) {
        // A terminal breaks a long code across lines, and a copy keeps the breaks.
        std::erase_if(text, [](unsigned char c) { return std::isspace(c) != 0; });
        const auto decoded = crypto::from_base64(text);
        // Words with their spaces gone may read as base64: what they decode to is no JSON.
        if (!decoded || !decoded->starts_with('{')) {
            throw std::runtime_error("This is not an invite code.");
        }
        text = *decoded;
    }
    // A code to paste holds the signed invite and its one-time key; a signed
    // invite is two lines, which do not read as one piece of JSON.
    std::optional<crypto::SigningKey> secret;
    if (const auto code_json = seventhslide::json::parse_limited(text, seventhslide::json::k_max_depth);
        code_json && code_json->is_object()) {
        const auto invite = code_json->find("invite");
        const auto seed = code_json->find("secret");
        if (invite == code_json->end() || !invite->is_string() || seed == code_json->end() || !seed->is_string()) {
            throw std::runtime_error("This is not an invite code.");
        }
        if (const auto bytes = crypto::from_base64(seed->get<std::string>())) {
            secret = crypto::SigningKey::from_seed(*bytes);
        }
        if (!secret) {
            throw std::runtime_error("This is not an invite code.");
        }
        text = invite->get<std::string>();
    }
    const auto envelope = unseal(text, "An invite");
    const auto* admin = envelope.signed_as(k_signed_as_admin);
    if (admin == nullptr) {
        throw std::runtime_error("An invite could not be read (not signed by an admin key)");
    }
    try {
        auto invite = Invite::from_json(envelope.body);
        if (secret && secret->public_key() != invite.proof) {
            throw std::runtime_error("This is not an invite code.");
        }
        return {std::move(invite), *admin, std::move(text), std::move(secret), {}};
    } catch (const std::invalid_argument& ex) {
        throw std::runtime_error(ex.what());
    }
}

SignedInvite join_entry_invite(std::string_view entry)
{
    const auto envelope = unseal(entry, k_what);
    const auto kind = envelope.body.find("kind");
    const auto invite = envelope.body.find("invite");
    if (kind == envelope.body.end() || *kind != "join" || invite == envelope.body.end() || !invite->is_string()) {
        throw std::runtime_error("This is not a member list entry joining a library.");
    }
    auto out = read_invite(invite->get<std::string>());
    out.secret.reset();  // an entry never holds one; if it did, it is no proof
    out.entry = std::string(entry);
    return out;
}

std::optional<SignedInvite> proved_invite(std::string_view entry, std::string_view library,
                                          const crypto::PublicKey& computer)
{
    try {
        auto added = detail::added_by(unseal(entry, k_what));
        if (added.computer.key != computer || added.invite.invite.library != library) {
            return std::nullopt;
        }
        added.invite.entry = std::string(entry);
        return std::move(added.invite);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

namespace {

/// ``entry`` parsed and checked, or why it is refused.
std::variant<std::shared_ptr<const Parsed>, std::string> parse_or_why(std::string_view library,
                                                                      const StoredEntry& entry)
{
    try {
        return std::make_shared<const Parsed>(parse(library, entry));
    } catch (const std::runtime_error& ex) {
        return std::string(ex.what());
    } catch (const json::exception& ex) {
        return std::string(ex.what());
    }
}

/// Works out the list some entries come to.
///
/// Whether an entry may be written goes by the list its writer had, worked out from the
/// entries it had seen: they are taken in order, so all that one had seen is settled
/// before it. That never changes, whatever comes. What the changes of authority cancel
/// of those that may be is then taken out, once, and the rest makes the list.
class Resolver {
public:
    /// ``refused``: those refused already, not among ``parsed``.
    Resolver(std::string_view library, const Entries& parsed, std::vector<Members::Refused> refused)
        : parsed_(parsed), basis_(parsed), refused_(basis_.facts.never), passed_(no_bits(parsed.size()))
    {
        out_.library = std::string(library);
        out_.refused = std::move(refused);
    }

    Members resolve()
    {
        for (const auto i : basis_.in_order) {
            if (refused_.contains(i)) {
                continue;
            }
            const auto stand = standing(basis_.changes, changes_passed(basis_.at[i].reached));
            try {
                ListHad(basis_, passed_, stand, i).check();
            } catch (const Refusal& ex) {
                refused_.emplace(i, ex.what());
                continue;
            }
            find_those_apart_from(i, stand);
            set_bit(passed_, i);
        }
        make_list(standing(basis_.changes, changes_passed(passed_)));
        say_what_is_known();
        return std::move(out_);
    }

private:
    /// ``i``, of whose writer's list the changes ``stand``, was made apart from each that
    /// passed before it but those its writer had in force. None of them had seen ``i``.
    void find_those_apart_from(std::size_t i, const Bits& stand)
    {
        auto& changes = basis_.changes;
        const auto take = [&](std::size_t other) {
            const bool seen = before(basis_.at, other, i);
            if (!seen || !changes.counts(other, stand)) {
                changes.are_apart(other, i, seen);
            }
        };
        if (changes.nth[i]) {
            each_bit(passed_, take);
            return;
        }
        // Only a change cancels anything.
        for (const auto e : changes.entries) {
            if (has_bit(passed_, e)) {
                take(e);
            }
        }
    }

    /// Of the changes of authority ``among`` the entries, those that passed. One that did not
    /// cancels nothing (``find_those_apart_from``), and there may be thousands: anybody on
    /// the list can write them, with no password.
    [[nodiscard]] Bits changes_passed(const Bits& among) const
    {
        const auto& entries = basis_.changes.entries;
        auto out = no_bits(entries.size());
        for (std::size_t k = 0; k < entries.size(); ++k) {
            if (has_bit(passed_, entries[k]) && has_bit(among, entries[k])) {
                set_bit(out, k);
            }
        }
        return out;
    }

    /// Why ``i``, which passed, does not count where the changes ``stand``.
    [[nodiscard]] std::string why_cancelled(std::size_t i, const Bits& stand) const
    {
        const auto& changes = basis_.changes;
        for (std::size_t k = 0; k < changes.entries.size(); ++k) {
            if (has_bit(stand, k) && has_bit(changes.cancelled_by[i], k)) {
                return cancelled_why(changes.authorities[changes.entries[k]], changes.authorities[i]);
            }
        }
        return "one of the removals that cancel each other in a ring";
    }

    /// The list, where the changes ``stand``, and why the others are refused.
    void make_list(const Bits& stand)
    {
        ListMade::Promotions cancelled;
        each_bit(passed_, [&](std::size_t i) {
            if (basis_.changes.counts(i, stand)) {
                return;
            }
            refused_.emplace(i, why_cancelled(i, stand));
            const auto& b = parsed_[i]->envelope.body;
            if (parsed_[i]->kind == "role" && edits(role_of(b, "role"))) {
                cancelled[text_of(b, "target")].push_back(i);
            }
        });
        ListMade list(out_, basis_, cancelled);
        for (const auto i : basis_.in_order) {
            if (!refused_.contains(i) && !list.take(i)) {
                refused_.emplace(i, "of no effect: the computer it is about is not on the list");
            }
        }
        for (const auto& [i, why] : refused_) {
            out_.refused.push_back({parsed_[i]->machine, parsed_[i]->sequence, why});
        }
    }

    /// What the list holds of the entries whatever counts.
    void say_what_is_known()
    {
        const auto& facts = basis_.facts;
        for (const auto& [key, givers] : facts.admins) {
            out_.admins.insert(key);
        }
        for (std::size_t i = 0; i < parsed_.size(); ++i) {
            if (basis_.at[i].reached.empty()) {
                out_.waiting.push_back({parsed_[i]->machine, parsed_[i]->sequence});
            }
        }
        if (out_.recovery) {
            out_.recovery_sure =
                std::ranges::any_of(facts.recoveries.at(*out_.recovery),
                                    [&](std::size_t giver) { return gives_sure(facts, parsed_, giver); });
        }
        // Entries name what their writer had of every computer the facts know, also
        // of one not on the list: what that wrote may have decided what counts.
        out_.heads = heads_of(parsed_, basis_.in_order);
        std::erase_if(out_.heads, [&](const auto& head) { return !facts.ids.contains(head.first); });
        for (const auto& [machine, id] : facts.ids) {
            if (out_.find(machine) == nullptr) {
                out_.never_on.emplace(machine, id.computer);
            }
        }
    }

    const Entries& parsed_;
    Basis basis_;
    /// Why each that does not count is refused, by entry.
    Reasons refused_;
    /// The entries that count by the list their writer had.
    Bits passed_;
    Members out_;
};

}  // namespace

/// The entries a store holds never change: each is read, parsed and its
/// signature checked once, and the list resolved again only when the
/// entries there are not those it was resolved from (one came, or one was
/// set aside). Every store on the folder lists the same files, so this
/// stays true whichever writes them.
struct SyncStore::MemberCache {
    std::mutex mutex;
    /// The library the entries were checked as entries of.
    std::string library;
    /// By computer and number: the entry parsed, or why it was refused.
    std::map<std::pair<std::string, std::int64_t>, std::variant<std::shared_ptr<const Parsed>, std::string>> entries;
    /// The last read made whole; none until one was. A read that fails
    /// leaves it as it was.
    std::shared_ptr<const MemberList::Read> last;
};

SyncStore::MemberCache& SyncStore::member_cache() const
{
    std::call_once(member_cache_made_, [this] { member_cache_ = std::make_shared<MemberCache>(); });
    return *member_cache_;
}

namespace {

/// What a list never read is known as.
const Members& never_read()
{
    static const Members none;
    return none;
}

/// And the entries it was resolved from.
const std::map<std::string, std::vector<std::int64_t>>& no_entries()
{
    static const std::map<std::string, std::vector<std::int64_t>> none;
    return none;
}

}  // namespace

const MemberList::Read* MemberList::now() const noexcept
{
    return now_ ? read_.get() : nullptr;
}

const Members& MemberList::known() const noexcept
{
    return read_ ? *read_ : never_read();
}

const std::map<std::string, std::vector<std::int64_t>>& MemberList::entries() const noexcept
{
    return read_ ? read_->entries_ : no_entries();
}

MemberList MemberList::cannot_read(const MemberList& last, std::string why)
{
    MemberList out;
    out.read_ = last.read_;
    out.why_ = std::move(why);
    return out;
}

MemberList member_list(SyncStore& store, std::string_view library)
{
    auto& cache = store.member_cache();
    const std::lock_guard lock(cache.mutex);
    if (cache.library != library) {
        cache.entries.clear();
        cache.last.reset();
        cache.library = std::string(library);
    }
    MemberList out;
    out.read_ = cache.last;
    try {
        // Made here alone: only a read made whole gives one (``now``).
        auto read = std::shared_ptr<MemberList::Read>(new MemberList::Read());
        for (const auto& machine : store.machines(Numbered::Members)) {
            for (const auto n : store.sequences(Numbered::Members, machine)) {
                read->names_.emplace_back(machine, n);
            }
        }
        if (cache.last && cache.last->names_ == read->names_) {
            out.now_ = true;
            return out;
        }
        // One set aside is let go of; one new is read.
        {
            const std::set<std::pair<std::string, std::int64_t>> here(read->names_.begin(), read->names_.end());
            std::erase_if(cache.entries, [&](const auto& entry) { return !here.contains(entry.first); });
        }
        Entries parsed;
        std::vector<Members::Refused> refused;
        for (const auto& name : read->names_) {
            read->entries_[name.first].push_back(name.second);
            auto it = cache.entries.find(name);
            if (it == cache.entries.end()) {
                const StoredEntry entry{name.first, name.second,
                                        store.read(Numbered::Members, name.first, name.second)};
                it = cache.entries.emplace(name, parse_or_why(library, entry)).first;
            }
            if (const auto* p = std::get_if<std::shared_ptr<const Parsed>>(&it->second)) {
                parsed.push_back(*p);
                read->parsed_[name.first].push_back(*p);
            } else {
                refused.push_back({name.first, name.second, std::get<std::string>(it->second)});
            }
        }
        static_cast<Members&>(*read) = Resolver(library, parsed, std::move(refused)).resolve();
        cache.last = read;
        out.read_ = std::move(read);
        out.now_ = true;
    } catch (const StoreUnreadable& ex) {
        out.why_ = std::string("This library's list of computers can't be read on this computer now. ") + ex.what()
                   + ". Nothing of the library syncs until it can be read; it is tried again.";
    }
    return out;
}

Members read_members(SyncStore& store, std::string_view library)
{
    auto list = member_list(store, library);
    if (const auto* now = list.now()) {
        return *now;
    }
    throw StoreUnreadable(list.unreadable());
}

std::optional<SignedInvite> own_invite(const MemberList::Read& list, std::string_view machine)
{
    const auto it = list.parsed_.find(std::string(machine));
    if (it == list.parsed_.end()) {
        return std::nullopt;
    }
    for (const auto& p : it->second) {
        if (p->kind != "join") {
            continue;
        }
        try {
            return join_entry_invite(p->text);
        } catch (const std::runtime_error&) {
            // not one to go by
        } catch (const json::exception&) {
            // not one to go by
        }
    }
    return std::nullopt;
}

bool wrote_one_of(const MemberList::Read& list, std::string_view machine,
                  std::initializer_list<std::string_view> kinds)
{
    const auto it = list.parsed_.find(std::string(machine));
    return it != list.parsed_.end() && std::ranges::any_of(it->second, [&](const auto& p) {
               return std::ranges::find(kinds, p->kind) != kinds.end();
           });
}

std::optional<std::string> moved_from(const MemberList::Read& list, std::string_view machine)
{
    const auto it = list.parsed_.find(std::string(machine));
    if (it == list.parsed_.end()) {
        return std::nullopt;
    }
    for (const auto& p : it->second) {
        if (p->kind == "move") {
            return p->envelope.body.value("from", std::string());
        }
    }
    return std::nullopt;
}

bool joined_here(const MemberList::Read& list, std::string_view machine)
{
    return wrote_one_of(list, machine, {"join", "move"});
}

std::optional<bool> made_here(const MemberList& list, std::string_view machine)
{
    if (const auto* now = list.now()) {
        return !joined_here(*now, machine);
    }
    return std::nullopt;
}

bool came_in_here(const MemberList::Read& list, std::string_view machine)
{
    return wrote_one_of(list, machine, {"join", "found", "move"});
}

bool invite_expired(const Invite& invite)
{
    return expired(invite.expires);
}

bool invite_expired(const InviteMade& invite)
{
    return expired(invite.expires);
}

std::vector<InviteMade> waiting_invites(const Members& list)
{
    std::vector<InviteMade> out;
    for (const auto& [id, made] : list.invites) {
        if (!invite_expired(made)) {
            out.push_back(made);
        }
    }
    std::ranges::sort(out, [](const InviteMade& a, const InviteMade& b) {
        return std::tie(a.expires, a.id) < std::tie(b.expires, b.id);
    });
    return out;
}

MemberLog::MemberLog(SyncStore& store, Identity me, std::string library)
    : store_(store), me_(std::move(me)), library_(std::move(library))
{
}

Members MemberLog::members() const
{
    return read_members(store_, library_);
}

json MemberLog::body(std::string_view kind) const
{
    const auto mine = store_.sequences(Numbered::Members, me_.machine);
    json seen = json::object();
    for (const auto& [machine, last] : members().heads) {
        if (machine != me_.machine) {
            seen[machine] = last;
        }
    }
    return {{"format", k_member_format},
            {"library", library_},
            {"machine", me_.machine},
            {"sequence", (mine.empty() ? 0 : mine.back()) + 1},
            {"seen", std::move(seen)},
            {"time", now_utc()},
            {"kind", std::string(kind)}};
}

void MemberLog::write(const json& body,
                      const std::vector<std::pair<std::string_view, const crypto::SigningKey*>>& signers)
{
    const auto text = seal(body, signers);
    // No other computer would take it (``Gate::member_entry``).
    if (text.size() > (body["kind"] == "name" ? k_largest_name_entry : k_largest_member_entry)) {
        throw std::runtime_error("This member list entry is larger than any computer takes.");
    }
    store_.write(Numbered::Members, me_.machine, body["sequence"].get<std::int64_t>(), text);
}

MemberLog::Founded MemberLog::found(std::string_view passphrase, crypto::BoxParams params)
{
    if (members().founded()) {
        throw std::logic_error("This library is a synced library already");
    }
    if (const auto problem = passphrase_problem(passphrase)) {
        throw std::invalid_argument(*problem);
    }
    // The founding entry is signed by the admin key it introduces.
    auto admin = crypto::SigningKey::generate();
    const auto recovery = crypto::SigningKey::generate();
    const auto locked = lock_admin_key(admin, passphrase, params);
    store_.write_admin_key(admin.public_key().fingerprint(), seal_admin_key(locked, admin));
    auto b = body("found");
    b["computer"] = computer_json({me_.machine, me_.key.public_key(), me_.computer});
    b["admin"] = admin.public_key().base64();
    b["recovery"] = recovery.public_key().base64();
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
    return {std::move(admin), recovery_code(recovery)};
}

void MemberLog::join(const SignedInvite& invite)
{
    if (invite.invite.library != library_) {
        throw std::runtime_error("This invite is for another library.");
    }
    if (invite_expired(invite.invite)) {
        throw std::runtime_error("This invite has expired. Ask for a new one.");
    }
    if (!invite.secret) {
        throw std::runtime_error("This invite is not one this SeventhSlide can use. Ask for a new one.");
    }
    if (me_.machine != joined_id(invite.invite.proof, me_.key.public_key())) {
        throw std::logic_error("A computer joins under the machine id its invite gives it");
    }
    if (!store_.sequences(Numbered::Members, me_.machine).empty()) {
        return;
    }
    auto b = body("join");
    for (const auto& [machine, last] : invite.invite.seen) {
        if (machine != me_.machine && b["seen"].value(machine, std::int64_t{0}) < last) {
            b["seen"][machine] = last;
        }
    }
    b["computer"] = computer_json({me_.machine, me_.key.public_key(), me_.computer});
    b["invite"] = invite.sealed;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_invite, &*invite.secret}});
}

std::map<std::string, std::int64_t> files_here(SyncStore& store, const Members& list)
{
    std::map<std::string, std::int64_t> out;
    for (const auto& member : list.members) {
        const auto& machine = member.first;
        // Those let go of here (old files) were here, every one.
        std::int64_t last = store.dropped_through(machine);
        for (const auto n : store.sequences(Numbered::Changes, machine)) {
            if (n > last + 1) {
                break;
            }
            last = std::max(last, n);
        }
        if (last > 0) {
            out.emplace(machine, last);
        }
    }
    return out;
}

void MemberLog::check_held(const std::map<std::string, std::int64_t>& held) const
{
    if (!held.empty()) {
        return;
    }
    const auto list = member_list(store_, library_);
    if (list.now() == nullptr) {
        throw StoreUnreadable(list.unreadable());
    }
    if (joined_here(*list.now(), me_.machine)) {
        throw std::runtime_error("This computer has nothing of the library yet. Try again once it has synced.");
    }
}

void MemberLog::withdraw_used(std::string_view target, const crypto::SigningKey& admin)
{
    const auto list = members();
    const auto* its = list.key_of(target);
    // Signed with another key it would only be refused, as what follows it is.
    if (its == nullptr || list.admin != admin.public_key()) {
        return;
    }
    std::set<std::string> used;
    const auto add = [&](const crypto::PublicKey& key, const std::string& invite) {
        if (key == *its && !invite.empty()) {
            used.insert(invite);
        }
    };
    for (const auto& [machine, other] : list.members) {
        add(other.key, other.invite);
    }
    // One by a join that does not count too: it may come to count.
    for (const auto& [machine, other] : list.never_on) {
        add(other.key, other.invite);
    }
    for (const auto& invite : used) {
        auto b = body("withdraw");
        b["invite"] = invite;
        write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
    }
}

void MemberLog::set_role(std::string_view target, Role role, const std::map<std::string, std::int64_t>& held,
                         const crypto::SigningKey& admin)
{
    const auto list = members();
    if (const auto* now = list.find(target); now != nullptr && !role_may_change(now->role, role)) {
        throw std::invalid_argument("A signage machine stays one, and no computer becomes one.");
    }
    if (!edits(role)) {
        check_held(held);
        withdraw_used(target, admin);
    }
    auto b = body("role");
    b["target"] = std::string(target);
    b["role"] = std::string(role_name(role));
    if (!edits(role)) {
        b["held"] = held;
    }
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
}

namespace {

/// How many files ``self``, which leaves the list, says it keeps: ``kept``, or
/// as many as the list counts, if those are more.
std::int64_t kept_of(const Member& self, std::int64_t kept)
{
    return self.files_kept == k_all_files ? kept : std::max(kept, self.files_kept);
}

}  // namespace

void MemberLog::set_key_holder(std::string_view target, bool holds, const crypto::SigningKey& admin)
{
    const auto list = members();
    if (const auto* now = list.find(target); holds && now != nullptr && !may_hold_admin_key(now->role)) {
        throw std::invalid_argument("A signage machine holds no admin key.");
    }
    auto b = body("holds_key");
    b["target"] = std::string(target);
    b["holds"] = holds;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
}

void MemberLog::leave(std::int64_t kept)
{
    const auto list = members();
    const auto* self = list.find(me_.machine);
    if (self == nullptr || self->removed) {
        throw std::runtime_error("This computer is not a member of the library.");
    }
    auto b = body("leave");
    b["files_kept"] = kept_of(*self, kept);
    write(b, {{k_signed_as_computer, &me_.key}});
}

void MemberLog::move(std::string_view from, std::int64_t kept)
{
    if (me_.machine != moved_id(from, me_.key.public_key())) {
        throw std::logic_error("A computer moves to the machine id that follows its own");
    }
    if (!store_.sequences(Numbered::Members, me_.machine).empty()) {
        return;
    }
    const auto list = members();
    const auto* left = list.find(from);
    if (left == nullptr || left->removed || left->key != me_.key.public_key()) {
        throw std::runtime_error("This computer is not a member of the library.");
    }
    auto b = body("move");
    b["computer"] = computer_json({me_.machine, me_.key.public_key(), me_.computer});
    b["from"] = std::string(from);
    b["files_kept"] = kept_of(*left, kept);
    write(b, {{k_signed_as_computer, &me_.key}});
}

void MemberLog::rename(std::string_view name, const Picture& picture)
{
    const auto list = members();
    const auto* self = list.find(me_.machine);
    if (self == nullptr || self->removed) {
        throw std::runtime_error("This computer is not a member of the library.");
    }
    if (!is_computer_name(name)) {
        throw std::invalid_argument("A computer's name is at most " + std::to_string(k_longest_computer_name)
                                    + " characters, with no line breaks or invisible characters.");
    }
    auto b = body("name");
    b["name"] = std::string(name);
    if (!picture.empty()) {
        b["picture"] = picture_to_json(picture);
    }
    write(b, {{k_signed_as_computer, &me_.key}});
}

void MemberLog::set_addresses(const std::vector<std::string>& addresses)
{
    const auto list = members();
    const auto* self = list.find(me_.machine);
    if (self == nullptr || self->removed) {
        throw std::runtime_error("This computer is not a member of the library.");
    }
    check_addresses(addresses);
    auto b = body("addresses");
    b["addresses"] = addresses;
    write(b, {{k_signed_as_computer, &me_.key}});
}

void MemberLog::remove(std::string_view target, const std::map<std::string, std::int64_t>& held,
                       const crypto::SigningKey& admin)
{
    check_held(held);
    withdraw_used(target, admin);
    auto ids = off_the_list(target, admin);
    ids.emplace_back(target);
    for (const auto& id : ids) {
        auto b = body("remove");
        b["target"] = id;
        b["held"] = held;
        write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
    }
}

std::vector<std::string> MemberLog::off_the_list(std::string_view target, const crypto::SigningKey& admin) const
{
    const auto list = members();
    const auto* key = list.key_of(target);
    if (key == nullptr || list.admin != admin.public_key()) {
        return {};
    }
    std::set<std::string> on;
    std::set<std::string> off;
    for (const auto& [machine, member] : list.members) {
        if (member.key == *key) {
            (member.removed && machine != target ? off : on).insert(member.joined_as);
        }
    }
    for (const auto& [machine, known] : list.never_on) {
        if (known.key == *key) {
            (machine != target ? off : on).insert(known.joined_as);
        }
    }
    std::vector<std::string> out;
    std::ranges::set_difference(off, on, std::back_inserter(out));
    return out;
}

void MemberLog::set_size_limit(std::int64_t bytes, const crypto::SigningKey& admin)
{
    if (bytes < 0) {
        throw std::invalid_argument("A size limit is not less than nothing");
    }
    auto b = body("limit");
    b["bytes"] = bytes;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
}

MemberLog::Founded MemberLog::replace_admin(std::string_view passphrase,
                                            const crypto::SigningKey& signer,
                                            crypto::BoxParams params)
{
    const auto current = members();
    if (!current.founded()) {
        throw std::logic_error("This library is not a synced library yet");
    }
    if (const auto problem = passphrase_problem(passphrase)) {
        throw std::invalid_argument(*problem);
    }
    const bool recovering = current.recovery == signer.public_key();
    auto admin = crypto::SigningKey::generate();
    const auto locked = lock_admin_key(admin, passphrase, params);
    store_.write_admin_key(admin.public_key().fingerprint(), seal_admin_key(locked, admin));
    auto b = body("admin");
    b["admin"] = admin.public_key().base64();
    std::string code;
    if (recovering) {
        // The code was used: someone may have seen it. A new one goes on
        // paper.
        const auto recovery = crypto::SigningKey::generate();
        b["recovery"] = recovery.public_key().base64();
        code = recovery_code(recovery);
    }
    write(b, {{k_signed_as_computer, &me_.key},
              {recovering ? k_signed_as_recovery : k_signed_as_admin, &signer}});
    return {std::move(admin), std::move(code)};
}

void MemberLog::withdraw_invite(std::string_view id, const crypto::SigningKey& admin)
{
    auto b = body("withdraw");
    b["invite"] = std::string(id);
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
}

std::string MemberLog::replace_recovery(const crypto::SigningKey& admin)
{
    const auto recovery = crypto::SigningKey::generate();
    auto b = body("recovery");
    b["recovery"] = recovery.public_key().base64();
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
    return recovery_code(recovery);
}

std::optional<crypto::SigningKey> MemberLog::unlock_admin(std::string_view passphrase) const
{
    const auto current = members();
    if (!current.admin) {
        throw std::runtime_error("This library is not a synced library yet.");
    }
    const auto fingerprint = current.admin->fingerprint();
    const auto held = store_.admin_keys();
    if (std::ranges::find(held, fingerprint) == held.end()) {
        throw std::runtime_error("This computer holds no copy of the library's admin key: it "
                                 "views the library, or has not caught up with a password change. "
                                 "Admin work is done on an editor computer, or a viewer given the key.");
    }
    const auto locked = read_locked_admin_key(store_.read_admin_key(fingerprint));
    if (!locked || locked->admin != *current.admin) {
        throw std::runtime_error("The library's locked admin key here is damaged. Another "
                                 "computer's copy of the library may still have a good one.");
    }
    return unlock_admin_key(*locked, passphrase);
}

std::string MemberLog::invite(Role role, std::string_view expires, const std::map<std::string, std::int64_t>& held,
                              const crypto::SigningKey& admin, std::string_view name,
                              const std::optional<ComputerAddress>& from)
{
    check_held(held);
    // What the invite would not read back as.
    if (from) {
        check_addresses(from->addresses);
    }
    Invite inv;
    inv.library = library_;
    inv.role = role;
    inv.expires = std::string(expires);
    inv.id = crypto::to_hex(crypto::random_bytes(8));
    inv.name = std::string(name);
    inv.from = from;
    // The invite has not seen what says it was made: its join would wait
    // for that entry wherever it came first, and the computer that made it
    // may be away from them all. Joined before that comes, it is not waiting.
    const auto list = members();
    inv.founding = list.founding;
    auto b = body("invite");
    b["invite"] = inv.id;
    b["role"] = std::string(role_name(role));
    b["expires"] = inv.expires;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
    inv.seen = list.heads;
    inv.files = held;
    // Not a signage machine: it holds nothing to let a computer in to.
    for (const auto& [machine, m] : list.members) {
        if (!m.removed && !m.addresses.empty() && holds_library(m.role)) {
            inv.through.push_back({m.machine, m.key, m.addresses});
        }
    }
    return invite_code(inv, admin);
}

}  // namespace seventhslide::sync
