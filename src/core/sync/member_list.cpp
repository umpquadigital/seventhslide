#include "seventhslide/sync/member_list.hpp"

#include "member_entries.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/admin_key.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/signed_file.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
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
    if (text_of(b, "machine") != machine) {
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

namespace {

using Parsed = detail::MemberEntry;
using Entries = std::vector<detail::MemberEntries::Entry>;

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

/// None is in ``bits`` past their end.
bool has_bit(const Bits& bits, std::size_t i)
{
    return i / k_bits < bits.size() && ((bits[i / k_bits] >> (i % k_bits)) & 1U) != 0;
}
bool have_common(const Bits& a, const Bits& b)
{
    return std::ranges::any_of(std::views::iota(std::size_t{0}, std::min(a.size(), b.size())),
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

/// What each of some entries had seen, and the entry itself: all that it names, and
/// what those had. Each comes after all it had seen.
std::vector<Bits> reached_by(const std::vector<std::vector<std::size_t>>& named)
{
    std::vector<Bits> out;
    out.reserve(named.size());
    for (std::size_t i = 0; i < named.size(); ++i) {
        auto& reached = out.emplace_back(no_bits(i + 1));
        for (const auto earlier : named[i]) {
            std::ranges::transform(out[earlier], reached, reached.begin(), std::bit_or<>());
        }
        set_bit(reached, i);
    }
    return out;
}

/// Whether entry ``a`` came before entry ``b``: ``b``'s writer had it.
bool before(const std::vector<Bits>& reached, std::size_t a, std::size_t b)
{
    return a != b && has_bit(reached[b], a);
}

/// The admin key ``p`` was signed with, or the invite of a join: none for others.
const crypto::PublicKey* admin_key_of(const Parsed& p)
{
    return p.kind == "join" ? &p.adds().invite.admin : p.envelope.signed_as(k_signed_as_admin);
}

/// Throws unless ``p`` holds what one of its kind says, beside what each has to
/// (``detail::read_entry``).
void check_shape(const Parsed& p)
{
    const auto& b = p.envelope.body;
    if (p.kind == "addresses") {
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
    } else if (p.kind != "found" && p.kind != "join" && p.kind != "name" && p.kind != k_seen_kind) {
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
        std::string machine;
        Members::Known computer;
        /// Each entry that gave it, in order: whoever goes on from an old copy of a
        /// disk may write one again, and so may whoever wants to have come in earlier.
        std::vector<std::size_t> added_by;
        /// How many its computer had had before.
        std::size_t nth = 0;
    };

    Facts() = default;
    Facts(const Facts&) = delete;  // ``chains`` points into it
    Facts& operator=(const Facts&) = delete;
    Facts(Facts&&) = default;
    Facts& operator=(Facts&&) = default;
    ~Facts() = default;

    std::map<std::string, Id> ids;
    /// By the first machine id of each computer, all it has had, each of ``ids``: it moved
    /// from one to the next.
    std::map<std::string, std::vector<const Id*>> chains;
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

/// Whether ``id`` had come in for the writer of ``i``.
bool came_in(const std::vector<Bits>& reached, const Facts::Id& id, std::size_t i)
{
    return std::ranges::any_of(id.added_by, [&](std::size_t adding) { return before(reached, adding, i); });
}

/// Whether the recovery code ``giver`` gave is sure for that.
bool gives_sure(const Facts& facts, const Entries& parsed, std::size_t giver)
{
    const auto use = facts.uses.find(giver);
    return parsed[giver]->kind == "found" || (use != facts.uses.end() && use->second);
}

/// The founding, and the keys given, into ``out``. By entry, whether it was signed
/// with an admin key given (a join: its invite).
std::vector<bool> read_keys(Facts& out, const Entries& parsed, const std::vector<Bits>& reached)
{
    std::vector<bool> by_password(parsed.size());
    for (std::size_t i = 0; i < parsed.size(); ++i) {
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
                                     [&](std::size_t giver) { return before(reached, giver, i); });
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
            out.ids.emplace(p.name.machine, Facts::Id{p.name.machine, {p.key(), true, {}, p.name.machine}, {i}});
        }
    }
    return by_password;
}

constexpr const char* k_not_a_member = "about a computer that is not a member";

Facts facts_of(const Entries& parsed, const std::vector<Bits>& reached)
{
    Facts out;
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        try {
            check_shape(*parsed[i]);
        } catch (const Refusal& ex) {
            out.never.emplace(i, ex.what());
        }
    }
    const auto by_password = read_keys(out, parsed, reached);
    // The moves, by what they move; the joins by one invite, a bit for each.
    std::map<std::pair<std::string, crypto::PublicKey>, std::vector<std::size_t>> moves;
    std::map<crypto::PublicKey, Bits> joins;
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        const auto& p = *parsed[i];
        if (!detail::adds_computer(p.kind) || out.never.contains(i)) {
            continue;
        }
        if (p.kind == "move") {
            moves[std::pair(p.adds().from, p.key())].push_back(i);
            out.never.emplace(i, "from a machine id that is not this computer's");
        } else if (p.kind == "found") {
            if (!out.ids.contains(p.name.machine)) {
                out.never.emplace(i, "the library was founded already");
            }
        } else if (!by_password[i]) {
            out.never.emplace(i, "its invite was not signed by the library's admin key");
        } else {
            set_bit(joins.try_emplace(p.adds().invite.invite.proof, no_bits(parsed.size())).first->second, i);
        }
    }
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        const auto& p = *parsed[i];
        if (p.kind != "join" || out.never.contains(i)) {
            continue;
        }
        const auto& invite = p.adds().invite.invite;
        auto had = reached[i];
        clear_bit(had, i);
        if (have_common(joins.at(invite.proof), had)) {
            out.never.emplace(i, "its invite had been used already");
        } else {
            const Members::Known computer{p.key(), holds_library(invite.role), invite.id, p.name.machine};
            out.ids.try_emplace(p.name.machine, Facts::Id{p.name.machine, computer, {}})
                .first->second.added_by.push_back(i);
            out.about[the("key", p.key().base64())].push_back(i);
        }
    }
    // Each computer's moves, one after the other.
    for (const auto& [first, id] : std::map(out.ids)) {
        auto& chain = out.chains[first];
        auto now = id;
        for (; !now.added_by.empty(); ++now.nth) {
            chain.push_back(&out.ids.emplace(now.machine, now).first->second);
            std::vector<std::size_t> on;
            if (const auto from = moves.find(std::pair(now.machine, now.computer.key)); from != moves.end()) {
                std::ranges::copy_if(from->second, std::back_inserter(on),
                                     [&](std::size_t move) { return came_in(reached, now, move); });
            }
            for (const auto move : on) {
                out.never.erase(move);
                now.machine = parsed[move]->name.machine;
            }
            now.added_by = std::move(on);
        }
    }
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        const auto& p = *parsed[i];
        const auto& b = p.envelope.body;
        if (out.never.contains(i)) {
            continue;
        }
        if (p.kind == "remove" || p.kind == "role" || p.kind == "holds_key") {
            // Anybody can work out the id a computer is to move to: what was written
            // of it before may not come to count by the move.
            const auto id = out.ids.find(text_of(b, "target"));
            if (id == out.ids.end() || !came_in(reached, id->second, i)) {
                out.never.emplace(i, k_not_a_member);
            } else {
                out.about[the("computer", id->second.computer.joined_as)].push_back(i);
            }
        } else if (p.kind == "leave") {
            if (const auto id = out.ids.find(p.name.machine); id != out.ids.end()) {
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
    if (p.kind == "found" || facts.never.contains(i) || !facts.ids.contains(p.name.machine)) {
        return out;
    }
    out.made_with = {computer(p.name.machine)};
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
        out.made_with.push_back(the("invite", p.adds().invite.invite.id));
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
Changes changes_among(const Entries& parsed, const Facts& facts)
{
    Changes out;
    out.authorities.resize(parsed.size());
    out.nth.resize(parsed.size());
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        out.authorities[i] = authority_of(parsed, facts, i);
        if (!out.authorities[i].ends.empty()) {
            out.entries.push_back(i);
        }
    }
    // By the id its computer joined under, as anybody may move on to a lower one; of one
    // computer's the later.
    std::ranges::reverse(out.entries);
    std::ranges::stable_sort(out.entries, {}, [&](std::size_t i) {
        return std::tie(out.authorities[i].kind, facts.ids.at(parsed[i]->name.machine).computer.joined_as);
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

/// For machine ids of one computer, from one on: that and all it moves on to from there.
constexpr auto k_and_after = std::numeric_limits<std::size_t>::max();

/// What is known of the entries whatever counts, and their changes of authority, which
/// ``Resolver::resolve`` completes.
struct Basis {
    /// In the order they are taken in.
    const Entries& parsed;
    /// By entry, what its writer had, and itself.
    std::vector<Bits> reached;
    /// By join, the entries its invite names: with what those had, all its maker had that
    /// may decide who is on the list (``MemberLog::invite``).
    std::map<std::size_t, std::vector<std::size_t>> invited;
    Facts facts;
    Changes changes;

    explicit Basis(const detail::MemberEntries& entries)
        : parsed(entries.whole()), reached(reached_by(entries.named())), facts(facts_of(parsed, reached)),
          changes(changes_among(parsed, facts))
    {
        for (std::size_t i = 0; i < parsed.size(); ++i) {
            if (parsed[i]->kind != "join") {
                continue;
            }
            const auto& seen = parsed[i]->adds().invite.invite.seen;
            std::ranges::copy_if(entries.named()[i], std::back_inserter(invited[i]), [&](std::size_t named) {
                return std::ranges::find(seen, parsed[named]->name.digest) != seen.end();
            });
        }
    }

    /// Whether the maker of the invite of ``join`` had ``i``.
    [[nodiscard]] bool invite_had(std::size_t join, std::size_t i) const
    {
        return std::ranges::any_of(invited.at(join), [&](std::size_t named) { return has_bit(reached[named], i); });
    }

    /// Whether ``id`` had come in for the maker of the invite of ``join``.
    [[nodiscard]] bool invite_saw(std::size_t join, const Facts::Id& id) const
    {
        return std::ranges::any_of(id.added_by, [&](std::size_t adding) { return invite_had(join, adding); });
    }

    /// How many ids of the computer that joined as ``first`` a ``join`` with its key takes
    /// the place of, from the first on: those that both it and its invite's maker had seen
    /// come in, or ``k_and_after`` if the maker had seen all that it had. None if it had
    /// seen none.
    [[nodiscard]] std::size_t takes_place_of(const std::string& first, std::size_t join) const
    {
        const auto [known, is_new] = taken_.try_emplace(std::pair(first, join), 0);
        if (is_new) {
            // Whoever had seen an id come in had seen those before it do so.
            const auto how_many = [&](const auto& had) {
                const auto& chain = facts.chains.at(first);
                return static_cast<std::size_t>(std::ranges::partition_point(chain, had) - chain.begin());
            };
            const auto seen = how_many([&](const Facts::Id* id) { return came_in(reached, *id, join); });
            const auto by_invite = how_many([&](const Facts::Id* id) { return invite_saw(join, *id); });
            known->second = seen == 0 ? 0 : seen <= by_invite ? k_and_after : by_invite;
        }
        return known->second;
    }

private:
    /// What ``takes_place_of`` said: it is asked for each entry of a computer that joined again.
    mutable std::map<std::pair<std::string, std::size_t>, std::size_t> taken_;
};

/// The list the writer of an entry had: what counts of the entries it had seen. It
/// is asked only for what says whether that entry may be written. What takes an id off
/// the list, and what gives the admin key, is here a question and in ``ListMade`` what an
/// entry does: a change to one of them is one to both.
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
            const auto& invite = p.adds().invite;
            check_key(k_admin_key, &invite.admin, "its invite was not signed by the library's admin key");
            if (last(the("invite", invite.invite.id), [](const Parsed&) { return true; }) != nullptr) {
                throw Refusal("its invite had been withdrawn");
            }
            return;
        }
        if (p.kind == "move") {
            const auto& from = facts_.ids.at(p.adds().from);
            const auto had = ids_had(from.computer);
            if (from.nth >= had) {
                throw Refusal("from a machine id that is not a member");
            }
            if (off(from, had)) {
                throw Refusal("from a machine id off the list");
            }
            if (!from.computer.holds_library) {
                throw Refusal("a signage machine holds no library to be apart in");
            }
            return;
        }
        check_writer(p);
        if (p.kind != "name" && p.kind != "addresses" && p.kind != "leave" && p.kind != k_seen_kind) {
            check_admin_work(p);
        }
    }

private:
    void check_writer(const Parsed& p) const
    {
        const auto id = facts_.ids.find(p.name.machine);
        const auto had = id != facts_.ids.end() ? ids_had(id->second.computer) : 0;
        if (had == 0 || id->second.nth >= had) {
            throw Refusal("written by a computer that is not a member");
        }
        if (id->second.computer.key != *p.envelope.signed_as(k_signed_as_computer)) {
            throw Refusal("signed with a key that is not that computer's");
        }
        if (off(id->second, had)) {
            throw Refusal("written by a computer that had been removed");
        }
    }

    void check_admin_work(const Parsed& p) const
    {
        const auto& b = p.envelope.body;
        if (!held_admin_key(p.name.machine)) {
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
        const auto had = ids_had(target);
        if (had == 0 || off(*facts_.chains.at(target.joined_as)[had - 1], had)) {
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
        return before(basis_.reached, e, i_) && has_bit(passed_, e) && basis_.changes.counts(e, stand_);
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

    /// How many machine ids ``computer`` had had, one after the other.
    [[nodiscard]] std::size_t ids_had(const Members::Known& computer) const
    {
        const auto& chain = facts_.chains.at(computer.joined_as);
        const auto end = std::ranges::find_if_not(chain, [&](const Facts::Id* id) {
            return first_adding(*id).has_value();
        });
        return static_cast<std::size_t>(end - chain.begin());
    }

    /// Whether ``id``, which had been on the list, was off it, its computer having
    /// had ``had`` ids: by what takes it off in ``ListMade`` (``leave``, ``remove``,
    /// ``move``, ``join``).
    [[nodiscard]] bool off(const Facts::Id& id, std::size_t had) const
    {
        // By a move on from it, or by a removal or a leave: one under a later id had seen
        // that move.
        if (had > id.nth + 1) {
            return true;
        }
        const auto took_off = [](const Parsed& p) { return p.kind == "remove" || p.kind == "leave"; };
        if (last(the("computer", id.computer.joined_as), took_off) != nullptr) {
            return true;
        }
        const auto joins = facts_.about.find(the("key", id.computer.key.base64()));
        return joins != facts_.about.end() && std::ranges::any_of(joins->second, [&](std::size_t join) {
                   return counts(join) && id.nth < basis_.takes_place_of(id.computer.joined_as, join);
               });
    }

    /// The first that counts there of the entries that add ``id``, as which it is on
    /// the list; none if none does.
    [[nodiscard]] std::optional<std::size_t> first_adding(const Facts::Id& id) const
    {
        const auto it = std::ranges::find_if(id.added_by, [&](std::size_t e) { return counts(e); });
        return it != id.added_by.end() ? std::optional(*it) : std::nullopt;
    }

    /// Whether the computer with ``machine`` held the admin key: it was an editor, or a
    /// viewer given it since it was last made one.
    [[nodiscard]] bool held_admin_key(const std::string& machine) const
    {
        const auto& first = facts_.ids.at(facts_.ids.at(machine).computer.joined_as);
        const auto* said = last(the("computer", first.machine),
                                [](const Parsed& p) { return p.kind == "role" || p.kind == "holds_key"; });
        if (said != nullptr && said->kind == "holds_key" && said->envelope.body.at("holds").get<bool>()) {
            return true;
        }
        const auto* role = last(the("computer", first.machine), [](const Parsed& p) { return p.kind == "role"; });
        if (role != nullptr) {
            return edits(role_of(role->envelope.body, "role"));
        }
        const auto& came = *basis_.parsed[first_adding(first).value_or(first.added_by.front())];
        return came.kind == "found" || edits(came.adds().invite.invite.role);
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
        : out_(out), basis_(basis), parsed_(basis.parsed), facts_(basis.facts), cancelled_(cancelled)
    {
    }

    /// The computer that ``i`` adds comes in under its machine id, as that entry says: of
    /// those that add it the first that counts. A join takes others off the list where it is
    /// placed itself (``take``), a move the one it leaves here already.
    void let_in(std::size_t i)
    {
        const auto& kind = parsed_[i]->kind;
        if (kind == "found") {
            found(i);
        } else if (kind == "join") {
            let_in_joined(i);
        } else {
            let_in_moved(i);
        }
    }

    /// Whether ``i`` had an effect: it has none if the computer it is about is not on
    /// the list, none of the entries that add it counting.
    bool take(std::size_t i)
    {
        const auto& kind = parsed_[i]->kind;
        if (kind == "join") {
            join(i);
        } else if (kind == "move") {
            return move(i);
        } else if (kind == "name" || kind == "addresses" || kind == "leave") {
            return speak_for_itself(i);
        } else if (kind == "role" || kind == "holds_key") {
            return change_member(i);
        } else if (kind != "found" && kind != k_seen_kind) {
            do_admin_work(i);
        }
        return true;
    }

private:
    [[nodiscard]] bool before(std::size_t a, std::size_t b) const { return sync::before(basis_.reached, a, b); }

    void found(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        auto founder = p.adds().computer;
        out_.admin = key_of(b, "admin");
        out_.recovery = key_of(b, "recovery");
        out_.founding = p.name.digest;
        founder.has_edited = true;
        founder.joined = time_of(b);
        founder.founded = true;
        add(std::move(founder));
    }

    /// What a computer says of itself: no password, as it can only ever be itself.
    bool speak_for_itself(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& b = p.envelope.body;
        const auto it = out_.members.find(p.name.machine);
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
        const auto nth = nth_of(self);
        take_off(self, {i, nth, k_and_after});
        for (auto* moved_on_to : chains_.at(self.joined_as) | std::views::drop(nth + 1)) {
            moved_on_to->files_kept = 0;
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
            InviteMade made{text_of(b, "invite"), role_of(b, "role"), text_of(b, "expires"), p.name.machine};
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
            take_off(*target, {i, nth_of(*target), k_and_after});
            limit(*target, i);
        }
    }

    /// The first machine id of the computer with ``machine``.
    [[nodiscard]] const std::string& first_of(const std::string& machine) const
    {
        return facts_.ids.at(machine).computer.joined_as;
    }
    /// Which of its computer's machine ids ``member`` is on the list under, or was.
    [[nodiscard]] std::size_t nth_of(const Member& member) const { return facts_.ids.at(member.machine).nth; }

    /// The entry ``by`` took machine ids of one computer off the list, from ``begin`` up to
    /// ``end``.
    struct TakenOff {
        std::size_t by;
        std::size_t begin;
        std::size_t end;
    };
    /// Takes the machine ids that ``off`` says of the computer of ``member`` off the list.
    void take_off(const Member& member, TakenOff off)
    {
        const auto& ids = chains_.at(member.joined_as);
        for (auto nth = off.begin; nth < std::min(off.end, ids.size()); ++nth) {
            ids[nth]->removed = true;
        }
        off_by_[member.joined_as].push_back(off);
    }
    /// For each machine id of the computer that joined as ``first``, whether ``i`` had seen
    /// it taken off the list.
    [[nodiscard]] std::vector<bool> gone_for(const std::string& first, std::size_t i)
    {
        const auto size = chains_.at(first).size();
        // By machine id, how many more entries take it off than take off the id before it.
        std::vector<std::int64_t> more(size + 1);
        for (const auto& off : off_by_[first]) {
            if (before(off.by, i)) {
                ++more[off.begin];
                --more[std::min(off.end, size)];
            }
        }
        std::vector<bool> out(size);
        std::int64_t by = 0;
        for (std::size_t nth = 0; nth < size; ++nth) {
            by += more[nth];
            out[nth] = by > 0;
        }
        return out;
    }

    /// The member that the computer with ``machine`` is under the last of its
    /// machine ids; none when it is not on the list under any.
    [[nodiscard]] Member* member_now(const std::string& machine)
    {
        const auto ids = chains_.find(first_of(machine));
        return ids != chains_.end() ? ids->second.back() : nullptr;
    }

    /// ``member`` is a member from now on, under the last of its machine ids.
    void add(Member member)
    {
        member.joined_as = first_of(member.machine);
        if (member.joined_as == member.machine) {
            joined_as_[member.key].push_back(member.machine);
        }
        const auto machine = member.machine;
        auto& added = out_.members.emplace(machine, std::move(member)).first->second;
        chains_[added.joined_as].push_back(&added);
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

    /// No more than ``files`` of those of ``member`` count from now on: so many its admin
    /// had, who knew of the entry ``editor`` if ``knew`` says so of it. Of an editor whose
    /// files are in doubt, so many do.
    void hold(Member& member, std::int64_t files, const auto& knew)
    {
        const auto doubt = in_doubt_.extract(member.machine);
        member.files_kept = !doubt.empty() && knew(doubt.mapped()) ? files : std::min(member.files_kept, files);
    }

    /// What ``i``, an admin's entry about ``target``, applied to it, holds the
    /// counts it had seen to: what the admin's computer had (``held``).
    void limit(const Member& target, std::size_t i)
    {
        Members::Limit out;
        out.held = counts_of(parsed_[i]->envelope.body, "held");
        for (auto* its : chains_.at(target.joined_as)) {
            out.about.insert(its->machine);
            hold(*its, count_in(out.held, its->machine), [&](std::size_t editor) { return before(editor, i); });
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
    void let_in_moved(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto it = out_.members.find(p.adds().from);
        if (it == out_.members.end()) {
            return;
        }
        auto& left = it->second;
        auto now = left;
        now.machine = p.name.machine;
        now.files_kept = edits(now.role) && !now.removed ? k_all_files : 0;
        left.files_kept = kept_leaving(left, number_of(p.envelope.body, "files_kept"));
        in_doubt_.erase(left.machine);
        take_off(left, {i, nth_of(left), nth_of(left) + 1});
        add(std::move(now));
    }

    /// Of several moves to one id that count, the first is that move, and no more files
    /// of the id it left count than each of them says.
    bool move(std::size_t i)
    {
        const auto& p = *parsed_[i];
        if (!out_.members.contains(p.name.machine)) {
            return false;
        }
        auto& left = out_.members.at(p.adds().from);
        left.files_kept = std::min(left.files_kept, number_of(p.envelope.body, "files_kept"));
        take_off(left, {i, nth_of(left), nth_of(left) + 1});
        return true;
    }

    /// A computer joining under a new machine id leaves those of its ids on
    /// the list that it and its invite saw join (``Basis::takes_place_of``). Of several
    /// joins under one id that count, each does so, and the first says the rest
    /// (``let_in_joined``).
    void join(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& invite = p.adds().invite.invite;
        // The ids of its computer it and its invite saw join: it leaves those on
        // the list, and of each keeps the change files the invite's maker had
        // (and any others built on), as it does where a leave or a removal it
        // had not seen took one off first. With one go those moved on to from it
        // that it had not seen. Any other stays beside it.
        for (const auto& first : joined_as_[p.key()]) {
            const auto& ids = chains_.at(first);
            const auto takes = std::min(basis_.takes_place_of(first, i), ids.size());
            if (takes == 0) {
                continue;
            }
            const auto gone = gone_for(first, i);
            take_off(*ids.front(), {i, 0, takes});
            for (std::size_t nth = 0; nth < takes; ++nth) {
                if (gone[nth]) {
                    continue;
                }
                // Of an id its maker had not seen, an invite can say nothing.
                const auto& machine = ids[nth]->machine;
                const auto said = count_in(invite.files, machine);
                hold(*ids[nth], said > 0 && basis_.invite_saw(i, facts_.ids.at(machine)) ? said : 0,
                     [&](std::size_t editor) { return basis_.invite_had(i, editor); });
            }
        }
    }
    /// It is on the list under the new machine id, as its invite says.
    void let_in_joined(std::size_t i)
    {
        const auto& p = *parsed_[i];
        const auto& invite = p.adds().invite.invite;
        auto joiner = p.adds().computer;
        joiner.role = invite.role;
        joiner.invite = invite.id;
        // A viewer or a signage machine from the start has no change files
        // that count.
        joiner.files_kept = edits(joiner.role) ? k_all_files : 0;
        joiner.has_edited = edits(joiner.role);
        joiner.joined = time_of(p.envelope.body);
        add(std::move(joiner));
        out_.invites_used.insert(invite.id);
        out_.invites.erase(invite.id);
    }

    Members& out_;
    const Basis& basis_;
    const Entries& parsed_;
    const Facts& facts_;
    const Promotions& cancelled_;
    /// By a computer's first machine id, what took any it has had off the list: its leaves,
    /// the removals, its moves, and its joins under another.
    std::map<std::string, std::vector<TakenOff>> off_by_;
    /// By a computer's first machine id, its member under each it has had, one after the
    /// other. They point into ``out_``, from whose members none is taken.
    std::map<std::string, std::vector<Member*>> chains_;
    /// The first machine ids of the computers with each key.
    std::map<crypto::PublicKey, std::vector<std::string>> joined_as_;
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
    return std::ranges::any_of(refused, [&](const Refused& r) { return r.entry.machine == machine; });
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

namespace {

constexpr std::string_view k_newer_invite = "This invite was made by a newer SeventhSlide. Update SeventhSlide on this "
                                            "computer, then use the invite again.";

}  // namespace

json Invite::to_json() const
{
    json list = json::array();
    for (const auto& s : through) {
        list.push_back({{"machine", s.machine}, {"key", s.key.base64()}, {"addresses", s.addresses}});
    }
    json out{{"format", k_invite_format},
             {"library", library},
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
        const auto format = j.find("format");
        if (format == j.end()) {
            throw std::invalid_argument("This invite was made by an earlier SeventhSlide. Update SeventhSlide on the "
                                        "computer that made it, then ask for a new one.");
        }
        if (!format->is_number_integer() || *format < k_invite_format) {
            throw Refusal("its format is not one");
        }
        if (*format > k_invite_format) {
            throw std::invalid_argument(std::string(k_newer_invite));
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
        if (!seen.is_array()) {
            throw Refusal("seen is not a list");
        }
        for (const auto& one : seen) {
            if (!one.is_string() || !is_fingerprint(one.get_ref<const std::string&>())) {
                throw Refusal("seen holds something but entries' digests");
            }
            out.seen.push_back(one.get<std::string>());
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
        throw std::invalid_argument(std::string("An invite could not be read (") + ex.what() + "). Ask for a new one.");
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
    const auto envelope = [&] {
        try {
            return unseal(text, "An invite");
        } catch (const NewerFormat&) {
            throw std::runtime_error(std::string(k_newer_invite));
        }
    }();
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

/// Works out the list some entries come to.
///
/// Whether an entry may be written goes by the list its writer had, worked out from the
/// entries it had seen: they are taken in order, so all that one had seen is settled
/// before it. That never changes, whatever comes. What the changes of authority cancel
/// of those that may be is then taken out, once, and the rest makes the list.
class Resolver {
public:
    Resolver(std::string_view library, const detail::MemberEntries& entries)
        : basis_(entries), parsed_(basis_.parsed), refused_(basis_.facts.never), passed_(no_bits(parsed_.size()))
    {
        out_.library = std::string(library);
        out_.ends = entries.ends();
        for (const auto& entry : entries.waiting()) {
            out_.waiting.push_back(entry->name);
        }
    }

    Members resolve()
    {
        for (std::size_t i = 0; i < parsed_.size(); ++i) {
            if (refused_.contains(i)) {
                continue;
            }
            const auto stand = standing(basis_.changes, changes_passed(basis_.reached[i]));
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
            const bool seen = before(basis_.reached, other, i);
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
        for (std::size_t i = 0; i < parsed_.size(); ++i) {
            // An id comes in where the first of the entries that give it is placed, whether
            // that one counts or not, so nothing an admin wrote about it is taken before.
            if (const auto id = basis_.facts.ids.find(parsed_[i]->name.machine);
                id != basis_.facts.ids.end() && id->second.added_by.front() == i) {
                const auto& giving = id->second.added_by;
                const auto counts = std::ranges::find_if(giving, [&](std::size_t e) { return !refused_.contains(e); });
                if (counts != giving.end()) {
                    list.let_in(*counts);
                }
            }
            if (!refused_.contains(i) && !list.take(i)) {
                refused_.emplace(i, "of no effect: the computer it is about is not on the list");
            }
        }
        for (const auto& [i, why] : refused_) {
            out_.refused.push_back({parsed_[i]->name, why});
        }
    }

    /// What the list holds of the entries whatever counts.
    void say_what_is_known()
    {
        const auto& facts = basis_.facts;
        if (out_.recovery) {
            out_.recovery_sure =
                std::ranges::any_of(facts.recoveries.at(*out_.recovery),
                                    [&](std::size_t giver) { return gives_sure(facts, parsed_, giver); });
        }
        for (const auto& [machine, id] : facts.ids) {
            if (out_.find(machine) == nullptr) {
                out_.never_on.emplace(machine, id.computer);
            }
        }
    }

    Basis basis_;
    const Entries& parsed_;
    /// Why each that does not count is refused, by entry.
    Reasons refused_;
    /// The entries that count by the list their writer had.
    Bits passed_;
    Members out_;
};

}  // namespace

/// A file of a member list entry that cannot be used: why, and whether an entry is
/// lost by that, which may have decided what counts, until it is had again. None is by
/// one that no computer would take.
struct Unusable {
    std::string why;
    bool lost = false;
};

/// The entries a store holds never change: each is read, parsed and its
/// signatures checked once, and the list worked out again only when the
/// files there are not those it was worked out from (one came, or one was
/// set aside). Every store on the folder lists the same files, so this
/// stays true whichever writes them. A lost one is read again each time: the
/// read may have failed for once, or the file have been had again.
struct SyncStore::MemberCache {
    using File = std::variant<detail::MemberEntries::Entry, Unusable>;

    std::mutex mutex;
    /// The library the entries were checked as entries of.
    std::string library;
    std::map<EntryName, File> files;
    /// Of ``files``, those that can be used; none until they are read again.
    std::shared_ptr<const detail::MemberEntries> entries;
    /// Those taken in since they were read, by digest (``EntryGate``).
    std::unordered_map<std::string, detail::MemberEntries::Entry> taken;
    /// The last read made whole; none until one was. A read that fails
    /// leaves it as it was.
    std::shared_ptr<const MemberList::Read> last;

    /// Read what came, and forget what went. Throws ``StoreUnreadable``.
    void read(SyncStore& store, std::string_view of_library);
    /// Whether an entry is lost: one that was here, or that one here names. By a join that
    /// waits none is: its computer writes it before what its invite names has come.
    [[nodiscard]] bool lost() const;
    /// The entry named ``digest``, if it is here with all it rests on; else none.
    [[nodiscard]] detail::MemberEntries::Entry find(const std::string& digest) const;
};

namespace {

bool is_lost(const std::pair<const EntryName, SyncStore::MemberCache::File>& file)
{
    const auto* unusable = std::get_if<Unusable>(&file.second);
    return unusable != nullptr && unusable->lost;
}

SyncStore::MemberCache::File read_file(const EntryName& name, const std::string& text, const std::string& library)
{
    try {
        auto entry = detail::read_entry(library, text);
        if (entry.name != name) {
            return Unusable{"it is not the entry its name says", true};
        }
        return std::make_shared<const detail::MemberEntry>(std::move(entry));
    } catch (const DamagedFile& ex) {
        return Unusable{ex.what(), true};
    } catch (const NewerFormat&) {
        // Whole, and not to be had again as one this program can read.
        throw StoreUnreadable("A newer version of SeventhSlide wrote part of it: update SeventhSlide on this computer");
    } catch (const std::runtime_error& ex) {
        return Unusable{ex.what()};
    }
}

}  // namespace

bool SyncStore::MemberCache::lost() const
{
    return std::ranges::any_of(files, is_lost)
           || std::ranges::any_of(entries->waiting(), [](const auto& entry) { return entry->kind != "join"; });
}

detail::MemberEntries::Entry SyncStore::MemberCache::find(const std::string& digest) const
{
    if (const auto it = taken.find(digest); it != taken.end()) {
        return it->second;
    }
    return entries->find(digest);
}

void SyncStore::MemberCache::read(SyncStore& store, std::string_view of_library)
{
    if (library != of_library) {
        files.clear();
        entries.reset();
        last.reset();
        library = std::string(of_library);
    }
    const auto here = store.entries();
    std::erase_if(files, is_lost);
    if (entries && taken.empty()
        && std::ranges::equal(here, files, {}, {}, [](const auto& file) { return file.first; })) {
        return;
    }
    entries.reset();
    taken.clear();
    std::erase_if(files, [&](const auto& file) { return !std::ranges::binary_search(here, file.first); });
    std::vector<detail::MemberEntries::Entry> usable;
    for (const auto& name : here) {
        auto it = files.find(name);
        if (it == files.end()) {
            it = files.emplace(name, read_file(name, store.read_entry(name), library)).first;
        }
        if (const auto* entry = std::get_if<detail::MemberEntries::Entry>(&it->second)) {
            usable.push_back(*entry);
        }
    }
    entries = std::make_shared<const detail::MemberEntries>(std::move(usable));
}

SyncStore::MemberCache& SyncStore::member_cache() const
{
    std::call_once(member_cache_made_, [this] { member_cache_ = std::make_shared<MemberCache>(); });
    return *member_cache_;
}

void SyncStore::share_member_cache(const SyncStore& other)
{
    static_cast<void>(other.member_cache());
    std::call_once(member_cache_made_, [&] { member_cache_ = other.member_cache_; });
}

namespace {

/// What a list never read is known as.
const Members& never_read()
{
    static const Members none;
    return none;
}

/// And its entries.
const detail::MemberEntries& no_entries()
{
    static const detail::MemberEntries none;
    return none;
}

}  // namespace

const MemberList::Read* MemberList::now() const noexcept
{
    return now_ && !lost_ ? read_.get() : nullptr;
}

const MemberList::Read* MemberList::but_for_lost() const noexcept
{
    return now_ ? read_.get() : nullptr;
}

const Members& MemberList::known() const noexcept
{
    return read_ ? *read_ : never_read();
}

const std::vector<std::string>& MemberList::ends() const noexcept
{
    return known().ends;
}

bool MemberList::has(const std::string& digest) const
{
    return read_ && read_->entries_->find(digest) != nullptr;
}

std::vector<EntryName> MemberList::beyond(const std::vector<std::string>& theirs) const
{
    return (read_ ? *read_->entries_ : no_entries()).beyond(theirs);
}

std::optional<EntryName> MemberList::name_of(const std::string& digest) const
{
    const auto entry = read_ ? read_->entries_->find(digest) : nullptr;
    return entry ? std::optional(entry->name) : std::nullopt;
}

std::vector<std::string> MemberList::latest(std::size_t most) const
{
    const auto& all = (read_ ? *read_->entries_ : no_entries()).whole();
    std::vector<std::string> out;
    for (const auto& entry : all | std::views::drop(all.size() - std::min(most, all.size()))) {
        out.push_back(entry->name.digest);
    }
    return out;
}

std::size_t MemberList::size() const
{
    return (read_ ? *read_->entries_ : no_entries()).whole().size();
}

std::vector<std::string> MemberList::last_of(const crypto::PublicKey& key) const
{
    return (read_ ? *read_->entries_ : no_entries()).last_of(key);
}

bool MemberList::had_lost(const crypto::PublicKey& key) const
{
    return read_
           && std::ranges::any_of(read_->entries_->waiting(), [&](const auto& entry) { return entry->key() == key; });
}

bool MemberList::lacks(std::string_view entry) const
{
    if (!read_ || !lost_) {
        return false;
    }
    std::string digest;
    try {
        digest = detail::read_entry(read_->library, entry).name.digest;
    } catch (const std::exception&) {
        return false;
    }
    return !has(digest)
           && (std::ranges::any_of(read_->refused, [&](const auto& r) { return r.entry.digest == digest; })
               || std::ranges::any_of(read_->entries_->waiting(), [&](const auto& waits) {
                      return std::ranges::find(waits->seen, digest) != waits->seen.end();
                  }));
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
    MemberList out;
    try {
        cache.read(store, library);
        if (!cache.last || cache.last->entries_ != cache.entries) {
            // Made here alone: only a read made whole gives one (``now``).
            auto read = std::shared_ptr<MemberList::Read>(new MemberList::Read());
            static_cast<Members&>(*read) = Resolver(library, *cache.entries).resolve();
            read->entries_ = cache.entries;
            for (const auto& [name, file] : cache.files) {
                if (const auto* unusable = std::get_if<Unusable>(&file)) {
                    read->refused.push_back({name, unusable->why});
                }
                if (name.sequence == 1) {
                    read->came_in_.insert(name.machine);
                }
            }
            cache.last = std::move(read);
        }
        out.now_ = true;
        out.lost_ = cache.lost();
        if (out.lost_) {
            out.why_ = "Part of this library's list of computers is missing on this computer. Nothing of the library "
                       "syncs until it has come from another computer. If it doesn't come, stop syncing the library "
                       "here, then join again with a new invite, or share it again if no other computer can invite.";
        }
    } catch (const StoreUnreadable& ex) {
        out.why_ = std::string("This library's list of computers can't be read on this computer now. ") + ex.what()
                   + ". Nothing of the library syncs until it can be read; it is tried again.";
    }
    out.read_ = cache.last;
    return out;
}

std::optional<std::vector<LetGo>> set_aside_lost(SyncStore& store, std::string_view library, std::string_view machine)
{
    auto& cache = store.member_cache();
    const std::lock_guard lock(cache.mutex);
    cache.read(store, library);
    if (!cache.lost()) {
        return std::vector<LetGo>();
    }
    const auto came_in = [&](const auto& entry) {
        return entry->name.machine == machine && detail::adds_computer(entry->kind);
    };
    if (std::ranges::none_of(cache.entries->whole(), came_in)) {
        return std::nullopt;
    }
    std::vector<LetGo> out;
    for (const auto& [name, file] : cache.files) {
        if (cache.entries->find(name.digest)) {
            continue;
        }
        LetGo gone{{}, name.machine, name.machine};
        if (const auto* entry = std::get_if<detail::MemberEntries::Entry>(&file)) {
            gone.kind = (*entry)->kind;
            const std::map<std::string_view, const char*> says{{"remove", "target"}, {"role", "target"},
                                                               {"holds_key", "target"}, {"move", "from"},
                                                               {"invite", "invite"}, {"withdraw", "invite"}};
            // Let in as signed, not as saying what its kind should.
            if (const auto field = says.find(gone.kind); field != says.end()) {
                const auto& body = (*entry)->envelope.body;
                if (const auto said = body.find(field->second); said != body.end() && said->is_string()) {
                    gone.about = said->get<std::string>();
                }
            }
        }
        store.set_aside_entry(name);
        out.push_back(std::move(gone));
    }
    return out;
}

struct EntryGate::State {
    /// Until a founding is here, the digests that it may have: a damaged file's, those that
    /// an entry here names, and the founding's in the invite this computer joined by.
    std::set<std::string> foundings;
    /// The entry checked last.
    detail::MemberEntries::Entry checked;
    std::string text;
};

EntryGate::EntryGate(SyncStore& store, std::string library, std::string_view machine)
    : store_(store), library_(std::move(library)), state_(std::make_unique<State>())
{
    auto& cache = store_.member_cache();
    const std::lock_guard lock(cache.mutex);
    cache.read(store_, library_);
    if (!cache.entries->whole().empty()) {
        return;
    }
    for (const auto& [name, file] : cache.files) {
        state_->foundings.insert(name.digest);
    }
    for (const auto& entry : cache.entries->waiting()) {
        state_->foundings.insert(entry->seen.begin(), entry->seen.end());
        if (entry->name.machine == machine && entry->kind == "join") {
            state_->foundings.insert(entry->adds().invite.invite.founding);
        }
    }
}

EntryGate::~EntryGate() = default;

void EntryGate::check(std::string_view digest, std::string_view text)
{
    const auto refuse = [](const std::string& why) {
        return std::runtime_error("A sync member list entry was refused: " + why + ".");
    };
    state_->checked.reset();
    auto entry = detail::read_entry(library_, text);
    const auto& [machine, sequence, named] = entry.name;
    if (named != digest) {
        throw DamagedFile("A sync member list entry is damaged: it is not the one asked for.");
    }
    auto& cache = store_.member_cache();
    const std::lock_guard lock(cache.mutex);
    if (!cache.entries) {
        cache.read(store_, library_);
    }
    if (entry.kind == "found") {
        // What another says is the founding is none: a computer founds its library once.
        const bool none = cache.entries->whole().empty() && cache.taken.empty();
        if (!none && !cache.find(named)) {
            throw refuse("this library was founded already");
        }
        if (none && !state_->foundings.contains(named)) {
            throw NotYet("A sync member list entry waits: no entry here names it as the library's founding.");
        }
    }
    bool follows = sequence == 1;
    for (const auto& one : entry.seen) {
        const auto earlier = cache.find(one);
        if (!earlier) {
            throw NotYet("A sync member list entry waits: an entry it names is not here.");
        }
        follows = follows || (earlier->name.machine == machine && earlier->name.sequence == sequence - 1
                              && earlier->key() == entry.key());
    }
    if (!follows) {
        throw refuse("it names no entry before it of the computer it says it is from");
    }
    state_->checked = std::make_shared<const detail::MemberEntry>(std::move(entry));
    state_->text = std::string(text);
}

void EntryGate::keep()
{
    const auto entry = std::exchange(state_->checked, nullptr);
    if (!entry) {
        throw std::logic_error("Asked to keep an entry that was not checked");
    }
    auto& cache = store_.member_cache();
    const std::lock_guard lock(cache.mutex);
    const auto here = cache.files.find(entry->name);
    try {
        if (here != cache.files.end() && std::holds_alternative<Unusable>(here->second)) {
            store_.replace_entry(entry->name, state_->text);
        } else {
            store_.write_entry(entry->name, state_->text);
        }
    } catch (const AlreadyThere&) {
        // One that waited here waits no more.
        cache.taken.emplace(entry->name.digest, entry);
        throw;
    }
    // Read as it was checked, not from the store again.
    cache.files.insert_or_assign(entry->name, entry);
    cache.taken.emplace(entry->name.digest, entry);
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
    for (const auto& entry : list.entries_->of(machine)) {
        if (entry->kind == "join") {
            return join_entry_invite(entry->text);
        }
    }
    return std::nullopt;
}

std::string called_itself(const MemberList::Read& list, std::string_view machine)
{
    std::string name;
    for (const auto& entry : list.entries_->of(machine)) {
        if (entry->kind == "name") {
            name = entry->envelope.body.at("name").get<std::string>();
        } else if (entry->added && !entry->added->computer.name.empty()) {
            name = entry->added->computer.name;
        }
    }
    return name;
}

bool joined_here(const MemberList::Read& list, std::string_view machine)
{
    return std::ranges::any_of(list.entries_->of(machine),
                               [](const auto& entry) { return entry->kind == "join" || entry->kind == "move"; });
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
    return list.came_in_.contains(std::string(machine));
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

bool MemberLog::wrote_here(std::string_view machine) const
{
    const auto list = member_list(store_, library_);
    if (list.now() == nullptr) {
        throw StoreUnreadable(list.unreadable());
    }
    return came_in_here(*list.now(), machine);
}

json MemberLog::body(std::string_view kind)
{
    // A computer's first entry adds it: it writes no other before.
    if (!detail::adds_computer(kind)) {
        name_in_few(me_.machine);
    }
    return body(kind, me_.machine, k_most_seen);
}

json MemberLog::body(std::string_view kind, const std::string& machine, std::size_t most) const
{
    const auto list = entries();
    std::int64_t last = 0;
    std::vector<std::string> seen;
    // Its own last one: each names the one before, though another here does too.
    for (const auto& entry : list->whole()) {
        if (entry->name.machine == machine && entry->name.sequence >= last) {
            last = entry->name.sequence;
            seen = {entry->name.digest};
        }
    }
    for (const auto& end : list->ends()) {
        if (seen.size() == most) {
            break;
        }
        if (std::ranges::find(seen, end) == seen.end()) {
            seen.push_back(end);
        }
    }
    return {{"format", k_member_format},
            {"library", library_},
            {"machine", machine},
            {"sequence", last + 1},
            {"seen", std::move(seen)},
            {"time", now_utc()},
            {"kind", std::string(kind)}};
}

void MemberLog::name_in_few(const std::string& machine)
{
    // Room beside them for its own last one.
    while (entries()->ends().size() >= k_most_seen) {
        write(body(k_seen_kind, machine, k_most_seen_by_seen), {{k_signed_as_computer, &me_.key}});
    }
}

std::shared_ptr<const detail::MemberEntries> MemberLog::entries() const
{
    const auto list = member_list(store_, library_);
    if (list.now() == nullptr) {
        throw StoreUnreadable(list.unreadable());
    }
    return list.now()->entries_;
}

void MemberLog::write(const json& body,
                      const std::vector<std::pair<std::string_view, const crypto::SigningKey*>>& signers)
{
    const auto text = seal_entry(body, signers);
    // Throws for one that no other computer would take.
    store_.write_entry(detail::read_entry(library_, text).name, text);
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
    if (wrote_here(me_.machine)) {
        return;
    }
    auto b = body("join");
    // What the invite names, all of it, and what else is here as far as there is room.
    auto seen = invite.invite.seen;
    for (const auto& end : entries()->ends()) {
        if (seen.size() < k_most_seen && std::ranges::find(seen, end) == seen.end()) {
            seen.push_back(end);
        }
    }
    b["seen"] = std::move(seen);
    b["computer"] = computer_json({me_.machine, me_.key.public_key(), me_.computer});
    b["invite"] = invite.sealed;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_invite, &*invite.secret}});
}

std::map<std::string, std::int64_t> files_here(SyncStore& store, const Members& list,
                                               const std::map<std::string, std::int64_t>& held)
{
    std::map<std::string, std::int64_t> out;
    for (const auto& member : list.members) {
        const auto& machine = member.first;
        // Those let go of here (old files) were here, every one. So was what a
        // snapshot brought, which the store may have no file of.
        std::int64_t last = store.dropped_through(machine);
        if (const auto it = held.find(machine); it != held.end()) {
            last = std::max(last, it->second);
        }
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
    if (wrote_here(me_.machine)) {
        return;
    }
    const auto list = members();
    const auto* left = list.find(from);
    if (left == nullptr || left->removed || left->key != me_.key.public_key()) {
        throw std::runtime_error("This computer is not a member of the library.");
    }
    name_in_few(std::string(from));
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
    const auto list = members();
    inv.founding = list.founding;
    auto b = body("invite");
    // Its join waits for what it names wherever it comes first, and this computer may be
    // away from them all. So it passes over those that say an invite, a name or addresses,
    // which decide nothing, and does not name the one below that says it was made: joined
    // before that comes, it is not waiting.
    const auto here = entries();
    inv.seen = here->ends_but([](const detail::MemberEntry& entry) {
        return entry.kind == "invite" || entry.kind == "name" || entry.kind == "addresses";
    });
    // With room in its join for the last entry of the computer joining.
    if (inv.seen.size() >= k_most_seen) {
        inv.seen = here->ends();
    }
    b["invite"] = inv.id;
    b["role"] = std::string(role_name(role));
    b["expires"] = inv.expires;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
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
