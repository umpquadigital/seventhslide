#include "seventhslide/sync/member_list.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/admin_key.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/now_utc.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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

/// Where an entry is placed among the others in one resolving (``order``).
struct Placed {
    std::int64_t depth = 0;
    /// A bit for each entry, set for those before it and itself. Bits, as a
    /// list may hold tens of thousands of entries that each come after all
    /// the earlier ones. None while it waits.
    std::vector<std::uint64_t> reached;
};
constexpr std::size_t k_bits = 64;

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
        // One that adds none is refused among the others (``genuine``), and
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
        at.reached.assign(parsed.size() / k_bits + 1, 0);
        for (const auto earlier : saw[i]) {
            const auto& e = placed[earlier];
            at.depth = std::max(at.depth, e.depth + 1);
            std::ranges::transform(at.reached, e.reached, at.reached.begin(), std::bit_or<>());
        }
        at.reached[i / k_bits] |= std::uint64_t{1} << (i % k_bits);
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
    return a != b && !reached.empty() && ((reached[a / k_bits] >> (a % k_bits)) & 1U) != 0;
}

/// What the entries say, whatever counts: the same on every computer that has
/// them, in whichever order they came.
struct Genuine {
    /// Each computer an entry added.
    std::map<std::string, Members::Known> computers;
    /// Each admin key given the list by an entry that one before it signed.
    std::set<crypto::PublicKey> admins;
    /// Why the others that found, join or move add no computer, by entry.
    std::map<std::size_t, std::string> no_computer;
};

/// Each admin key given the list, into ``out``, and the first founding.
void read_keys(Genuine& out, const Entries& parsed, const std::vector<std::size_t>& in_order)
{
    std::set<crypto::PublicKey> recoveries;
    bool founded = false;
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        const auto& b = p.envelope.body;
        const auto* by_admin = p.envelope.signed_as(k_signed_as_admin);
        const auto* by_recovery = p.envelope.signed_as(k_signed_as_recovery);
        const bool founds = p.kind == "found" && !founded && std::holds_alternative<detail::Added>(p.added);
        const bool recovers = by_recovery != nullptr && recoveries.contains(*by_recovery);
        if (!founds && !recovers && (by_admin == nullptr || !out.admins.contains(*by_admin))) {
            continue;
        }
        try {
            if (founds || p.kind == "admin") {
                out.admins.insert(key_of(b, "admin"));
            }
            if (founds || (p.kind == "admin" && recovers) || (p.kind == "recovery" && !recovers)) {
                recoveries.insert(key_of(b, "recovery"));
            }
        } catch (const Refusal&) {
            // It gives none.
        }
        if (founds) {
            founded = true;
            out.computers.emplace(p.machine, Members::Known{std::get<detail::Added>(p.added).computer.key, true});
        }
    }
}

Genuine genuine(const Entries& parsed, const std::vector<std::size_t>& in_order, const std::vector<Placed>& at)
{
    Genuine out;
    read_keys(out, parsed, in_order);
    // The moves, by what they move; the joins by one invite, a bit for each.
    std::map<std::pair<std::string, crypto::PublicKey>, std::size_t> moves;
    std::map<crypto::PublicKey, std::vector<std::uint64_t>> joins;
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        if (!adds_computer(p)) {
            continue;
        }
        const auto* added = std::get_if<detail::Added>(&p.added);
        if (added == nullptr) {
            out.no_computer.emplace(i, std::get<std::string>(p.added));
        } else if (p.kind == "move") {
            moves.emplace(std::pair(added->from, added->computer.key), i);
            out.no_computer.emplace(i, "from a machine id that is not this computer's");
        } else if (p.kind == "found") {
            if (!out.computers.contains(p.machine)) {
                out.no_computer.emplace(i, "the library was founded already");
            }
        } else if (!out.admins.contains(added->invite.admin)) {
            out.no_computer.emplace(i, "its invite was not signed by the library's admin key");
        } else {
            auto& same = joins[added->invite.invite.proof];
            same.resize(parsed.size() / k_bits + 1);
            same[i / k_bits] |= std::uint64_t{1} << (i % k_bits);
        }
    }
    for (const auto i : in_order) {
        const auto& p = *parsed[i];
        if (p.kind != "join" || out.no_computer.contains(i)) {
            continue;
        }
        const auto& added = std::get<detail::Added>(p.added);
        const auto& same = joins.at(added.invite.invite.proof);
        const auto& reached = at[i].reached;
        const auto own = std::uint64_t{1} << (i % k_bits);
        bool used = false;
        for (std::size_t word = 0; word < same.size() && !used; ++word) {
            used = (same[word] & reached[word] & ~(word == i / k_bits ? own : 0)) != 0;
        }
        if (used) {
            out.no_computer.emplace(i, "its invite had been used already");
        } else {
            out.computers.emplace(p.machine,
                                  Members::Known{added.computer.key, holds_library(added.invite.invite.role)});
        }
    }
    // Each computer's moves, one after the other.
    std::vector<std::pair<std::string, Members::Known>> moving(out.computers.begin(), out.computers.end());
    while (!moving.empty()) {
        const auto [from, known] = std::move(moving.back());
        moving.pop_back();
        if (const auto it = moves.find(std::pair(from, known.key)); it != moves.end()) {
            out.no_computer.erase(it->second);
            const auto& to = *parsed[it->second];
            out.computers.emplace(to.machine, known);
            moving.emplace_back(to.machine, known);
        }
    }
    return out;
}

/// What an entry that counted did to who may do what, and under which keys:
/// what it may cancel, and what may cancel it.
struct Effect {
    std::optional<crypto::PublicKey> admin_signer;
    std::optional<crypto::PublicKey> recovery_signer;
    /// The admin key that signed the invite a join used, and that invite's id.
    std::optional<crypto::PublicKey> invite_signer;
    std::optional<std::string> joined_by;
    /// It ends a computer's say (a removal), or a key's.
    std::optional<std::string> ends_machine;
    std::optional<crypto::PublicKey> ends_admin;
    std::optional<crypto::PublicKey> ends_recovery;
    /// It ends an invite (a withdrawal).
    std::optional<std::string> ends_invite;
    /// The machine id a computer moved on from (``MemberLog::move``), whose
    /// end ends it.
    std::optional<std::string> moved_from;
    /// Which wins where two cancel each other: lower first.
    int rank = 3;
    bool founding = false;

    [[nodiscard]] bool ends_any() const
    {
        return ends_machine.has_value() || ends_admin.has_value() || ends_recovery.has_value()
               || ends_invite.has_value();
    }
};

constexpr int k_rank_recovery = 0;
constexpr int k_rank_removal = 1;
constexpr int k_rank_password = 2;
/// Cancelled by any of those, and cancelling none of them.
constexpr int k_rank_withdrawal = 3;

/// Whether ``e`` cancels ``v``, were ``v`` made apart from it.
bool cancels(const Effect& e, const Parsed& vp, const Effect& v)
{
    if (v.founding) {
        return false;
    }
    if (e.ends_machine && (vp.machine == *e.ends_machine || v.moved_from == e.ends_machine)) {
        return true;
    }
    if (e.ends_admin
        && ((v.admin_signer && *v.admin_signer == *e.ends_admin)
            || (v.invite_signer && *v.invite_signer == *e.ends_admin))) {
        return true;
    }
    if (e.ends_invite && v.joined_by && *v.joined_by == *e.ends_invite) {
        return true;
    }
    return e.ends_recovery && v.recovery_signer && *v.recovery_signer == *e.ends_recovery;
}

/// Why ``v`` is refused, cancelled by ``e``.
std::string cancelled_why(const Effect& e)
{
    if (e.ends_machine) {
        return "written apart from its computer's removal";
    }
    if (e.ends_admin) {
        return "made with an admin key replaced meanwhile (the password was changed)";
    }
    if (e.ends_invite) {
        return "its invite was withdrawn";
    }
    return "made with a recovery key replaced meanwhile";
}

/// One pass over the entries in order, each checked against the list as it
/// stands when it is reached; those in ``cancelled`` are passed over.
///
/// An entry made with a key, or by a computer, that an entry it had not seen
/// ended is not refused here: by its writer's lights it was good. It counts
/// provisionally: its effect is noted, for the cancelling to weigh it
/// against what ended its authority, but it changes nothing. The cancelling
/// always settles it (what ended its authority cancels it, or it cancels
/// that), and the next pass takes it as it is then.
class Resolver {
public:
    /// The entries passed over: cancelled, or adding no computer
    /// (``Genuine::no_computer``).
    using Cancelled = std::set<std::size_t>;
    /// By machine id, the entries that make it an editor and do not count, as
    /// an earlier pass found them (``uncounted_promotions``).
    using Promotions = std::map<std::string, std::vector<std::size_t>>;

    Resolver(Members& out, const Entries& parsed, const std::vector<Placed>& placed, const Genuine& genuine,
             const Cancelled& cancelled, const Promotions& uncounted)
        : out_(out), parsed_(parsed), placed_(placed), genuine_(genuine), cancelled_(cancelled),
          uncounted_(uncounted), effects_(parsed.size())
    {
    }

    /// ``i``'s effect once it counted, provisionally or not; null while not.
    [[nodiscard]] const Effect* effect(std::size_t i) const
    {
        return counted_.contains(i) ? &effects_[i] : nullptr;
    }

    void run(const std::vector<std::size_t>& in_order)
    {
        for (const auto i : in_order) {
            if (cancelled_.contains(i)) {
                continue;
            }
            try {
                apply(i);
                counted_.insert(i);
            } catch (const Refusal& ex) {
                refuse(i, ex.what());
            } catch (const json::exception& ex) {
                refuse(i, ex.what());
            }
        }
    }

    /// ``i`` refused, for ``why``.
    void refuse(std::size_t i, std::string why)
    {
        out_.refused.push_back({parsed_[i]->machine, parsed_[i]->sequence, std::move(why)});
    }

    /// The entries making a computer an editor, signed with an admin key the
    /// list was given, that do not count. Some computer may have counted one,
    /// and the computer it names have gone by it.
    [[nodiscard]] Promotions uncounted_promotions(const std::vector<std::size_t>& in_order) const
    {
        Promotions out;
        for (const auto i : in_order) {
            const auto& p = *parsed_[i];
            const auto* admin = p.envelope.signed_as(k_signed_as_admin);
            if (p.kind != "role" || counted_.contains(i) || admin == nullptr || !genuine_.admins.contains(*admin)
                || p.envelope.body.value("role", json()) != role_name(Role::Editor)) {
                continue;
            }
            if (const auto target = p.envelope.body.find("target");
                target != p.envelope.body.end() && target->is_string()) {
                out[target->get<std::string>()].push_back(i);
            }
        }
        return out;
    }

private:
    [[nodiscard]] bool before(std::size_t a, std::size_t b) const
    {
        return sync::before(placed_, a, b);
    }

    /// How an entry stands with a key or a computer: current, ended by an
    /// entry it had not seen (provisional), or not at all.
    enum class Standing { Current, Provisional, None };

    Standing standing(std::size_t i, const crypto::PublicKey& key,
                      const std::optional<crypto::PublicKey>& current,
                      const std::map<crypto::PublicKey, std::size_t>& ended) const
    {
        if (current && key == *current) {
            return Standing::Current;
        }
        const auto it = ended.find(key);
        if (it != ended.end() && !before(it->second, i)) {
            return Standing::Provisional;
        }
        return Standing::None;
    }

    /// How ``i`` stands signed as ``as``, if it is.
    Standing signed_standing(std::size_t i, std::string_view as) const
    {
        const auto* signer = parsed_[i]->envelope.signed_as(as);
        if (signer == nullptr) {
            return Standing::None;
        }
        return as == k_signed_as_admin
                   ? standing(i, *signer, out_.admin, admin_ended_)
                   : standing(i, *signer, out_.recovery, recovery_ended_);
    }

    void apply(std::size_t i)
    {
        const auto& p = *parsed_[i];
        auto& effect = effects_[i];
        const auto& b = p.envelope.body;
        const auto* computer_key = p.envelope.signed_as(k_signed_as_computer);
        if (computer_key == nullptr) {
            throw Refusal("not signed by a computer");
        }
        if (p.kind == "found") {
            auto founder = std::get<detail::Added>(p.added).computer;
            out_.admin = key_of(b, "admin");
            out_.recovery = key_of(b, "recovery");
            out_.founding = p.digest;
            founder.has_edited = true;
            founder.joined = time_of(b);
            founder.founded = true;
            out_.members.emplace(founder.machine, std::move(founder));
            effect.founding = true;
            return;
        }
        if (!out_.founded()) {
            throw Refusal("before the library was founded");
        }
        if (p.kind == "join") {
            join(i);
            return;
        }
        if (p.kind == "move") {
            move(i);
            return;
        }

        // The writer: a member that may write, or one off the list by an
        // entry it had not seen.
        const auto* writer = out_.find(p.machine);
        if (writer == nullptr) {
            throw Refusal("written by a computer that is not a member");
        }
        if (writer->key != *computer_key) {
            throw Refusal("signed with a key that is not that computer's");
        }
        bool provisional = false;
        if (writer->removed) {
            const auto off = removed_by_.at(p.machine);  // every member off the list is in it
            if (before(off, i)) {
                throw Refusal("written by a computer that had been removed");
            }
            // A leave or a removal cancels it. Its computer joining again
            // under another machine id does not: it was written before.
            provisional = parsed_[off]->kind != "join";
        }
        if (!provisional && !writer->has_admin_key() && p.kind != "leave" && p.kind != "name"
            && p.kind != "addresses") {
            // A viewer given the admin key does admin work there: the admin
            // signature below is what counts for that. A signage machine
            // holds none, so does none, whatever signs it.
            throw Refusal("written by a computer that may not");
        }

        if (p.kind == "name") {
            // A computer names itself: no password, as it can only ever be
            // itself. Its later names come after, each with its picture.
            const auto name = text_of(b, "name");
            if (!is_computer_name(name)) {
                throw Refusal("its name is not one a computer may go by");
            }
            if (!provisional) {
                auto& self = out_.members.at(p.machine);
                self.name = name;
                const auto picture = b.find("picture");
                self.picture = picture != b.end() ? picture_from_json(*picture) : Picture{};
            }
            return;
        }

        if (p.kind == "addresses") {
            // Where a computer takes connections: its say alone, as its
            // name is.
            auto addresses = addresses_of(b);
            if (!provisional) {
                out_.members.at(p.machine).addresses = std::move(addresses);
            }
            return;
        }

        if (p.kind == "leave") {
            // A computer takes itself off the list: no password, as it can
            // only ever be itself. What it wrote so far counts.
            auto& self = out_.members.at(p.machine);
            const auto kept = number_of(b, "files_kept");
            effect.ends_machine = self.machine;
            effect.rank = k_rank_removal;
            if (!provisional) {
                self.files_kept = kept_leaving(self, kept);
                self.removed = true;
                removed_by_.emplace(self.machine, i);
            }
            return;
        }

        if (p.kind == "admin") {
            // The recovery code's: a forgotten password. The code is spent.
            if (const auto by_code = signed_standing(i, k_signed_as_recovery);
                by_code != Standing::None) {
                effect.recovery_signer = *p.envelope.signed_as(k_signed_as_recovery);
                effect.ends_recovery = effect.recovery_signer;
                effect.ends_admin = out_.admin;
                effect.rank = k_rank_recovery;
                const auto admin = key_of(b, "admin");
                const auto recovery = key_of(b, "recovery");
                if (provisional || by_code == Standing::Provisional) {
                    return;
                }
                admin_ended_.emplace(*out_.admin, i);
                recovery_ended_.emplace(*out_.recovery, i);
                out_.admin = admin;
                out_.recovery = recovery;
                out_.invites.clear();  // signed with the key it ended, they admit no one
                return;
            }
            // The password's: a new password. The code stands.
            if (const auto by_password = signed_standing(i, k_signed_as_admin);
                by_password != Standing::None) {
                if (b.contains("recovery")) {
                    throw Refusal("a new password does not change the recovery code");
                }
                effect.admin_signer = *p.envelope.signed_as(k_signed_as_admin);
                effect.ends_admin = effect.admin_signer;
                effect.rank = k_rank_password;
                const auto admin = key_of(b, "admin");
                if (provisional || by_password == Standing::Provisional) {
                    return;
                }
                admin_ended_.emplace(*out_.admin, i);
                out_.admin = admin;
                out_.invites.clear();  // signed with the key it ended, they admit no one
                return;
            }
            throw Refusal("not signed by the admin key or the recovery key");
        }

        const auto by_password = signed_standing(i, k_signed_as_admin);
        if (by_password == Standing::None) {
            throw Refusal("not signed by the library's admin key");
        }
        effect.admin_signer = *p.envelope.signed_as(k_signed_as_admin);
        provisional = provisional || by_password == Standing::Provisional;

        if (p.kind == "recovery") {
            const auto recovery = key_of(b, "recovery");
            effect.ends_recovery = out_.recovery;
            effect.rank = k_rank_password;
            if (!provisional) {
                recovery_ended_.emplace(*out_.recovery, i);
                out_.recovery = recovery;
            }
        } else if (p.kind == "role") {
            bool left = false;
            auto& target = target_of(b, left);
            const auto role = role_of(b, "role");
            if (!role_may_change(target.role, role)) {
                throw Refusal("a signage machine is one for good, and no computer becomes one");
            }
            auto held = edits(role) ? std::map<std::string, std::int64_t>{} : counts_of(b, "held");
            if (provisional) {
                return;
            }
            if (!left) {
                // All its files count by this if it was never an editor: what
                // it wrote as a viewer nobody dropped. One that was may have
                // had some dropped everywhere: it moves first
                // (``Member::to_move``).
                if (edits(role) && !target.has_edited && !target.by_move && !promoted_before(target.machine, i)) {
                    target.files_kept = k_all_files;
                }
                if (!edits(role) && edits(target.role)) {
                    target.holds_admin_key = false;  // given again, if wanted
                }
                target.has_edited = target.has_edited || edits(role);
                target.role = role;
            }
            if (!edits(role)) {
                limit(target, std::move(held));
            }
        } else if (p.kind == "holds_key") {
            bool left = false;
            auto& target = target_of(b, left);
            const auto holds = field(b, "holds");
            if (!holds.is_boolean()) {
                throw Refusal("holds is not yes or no");
            }
            if (holds.get<bool>() && !may_hold_admin_key(target.role)) {
                throw Refusal("a signage machine holds no admin key");
            }
            if (!left && !provisional) {
                target.holds_admin_key = holds.get<bool>();
            }
        } else if (p.kind == "remove") {
            // One its computer left by joining again is removed all the same,
            // as it would have been, placed before the join.
            bool left = false;
            auto& target = target_of(b, left);
            auto held = counts_of(b, "held");
            effect.ends_machine = target.machine;
            effect.rank = k_rank_removal;
            if (!provisional) {
                target.removed = true;
                removed_by_.emplace(target.machine, i);
                limit(target, std::move(held));
            }
        } else if (p.kind == "limit") {
            const auto bytes = number_of(b, "bytes");
            if (!provisional) {
                out_.size_limit = bytes;
            }
        } else if (p.kind == "invite") {
            InviteMade made{text_of(b, "invite"), role_of(b, "role"), text_of(b, "expires"), p.machine};
            if (!provisional && !out_.invites_used.contains(made.id) && !out_.invites_withdrawn.contains(made.id)) {
                out_.invites.insert_or_assign(made.id, std::move(made));
            }
        } else if (p.kind == "withdraw") {
            // As a removal ends a computer's say, this ends the invite's: a
            // join by it made apart from this is cancelled (``cancels``).
            auto id = text_of(b, "invite");
            effect.ends_invite = id;
            effect.rank = k_rank_withdrawal;
            if (!provisional) {
                out_.invites.erase(id);
                out_.invites_withdrawn.insert(std::move(id));
            }
        } else {
            throw Refusal("of a kind this SeventhSlide does not know: " + p.kind);
        }
    }

    /// The member an admin's entry is about: on the list, or (``left``) off
    /// it as its computer joined again under another machine id, where the
    /// entry changes only how many of its files count, as it would have,
    /// placed before the join. One its computer moved on from (``move``) is
    /// the one it moved to: what an admin did to a computer holds wherever
    /// it carries on.
    Member& target_of(const json& b, bool& left)
    {
        const auto named = text_of(b, "target");
        auto it = out_.members.find(named);
        if (it == out_.members.end()) {
            throw Refusal("about a computer that is not a member");
        }
        for (auto to = moved_to_.find(it->first); to != moved_to_.end(); to = moved_to_.find(it->first)) {
            it = out_.members.find(to->second);
        }
        left = it->second.removed;
        if (left && parsed_[removed_by_.at(it->first)]->kind != "join") {
            throw Refusal("about a computer that is not a member");
        }
        return it->second;
    }

    /// Whether an entry that does not count made ``machine`` an editor before
    /// ``i`` does, or apart from it.
    [[nodiscard]] bool promoted_before(const std::string& machine, std::size_t i) const
    {
        const auto it = uncounted_.find(machine);
        return it != uncounted_.end()
               && std::ranges::any_of(it->second, [&](std::size_t other) { return !before(i, other); });
    }

    /// How many files of ``self`` count once its computer takes it off the
    /// list, keeping ``kept``: its word as an editor on the list, never more
    /// than before from any other.
    [[nodiscard]] static std::int64_t kept_leaving(const Member& self, std::int64_t kept)
    {
        return !self.removed && edits(self.role) ? kept : std::min(self.files_kept, kept);
    }

    /// What an admin's entry about ``target``, applied to it, holds the counts
    /// it had seen to: ``held``, what the admin's computer had.
    void limit(const Member& target, std::map<std::string, std::int64_t> held)
    {
        Members::Limit out;
        out.about.insert(target.machine);
        for (auto from = moved_from_.find(target.machine); from != moved_from_.end();
             from = moved_from_.find(from->second)) {
            out.about.insert(from->second);
        }
        for (const auto& machine : out.about) {
            auto& files_kept = out_.members.at(machine).files_kept;
            files_kept = std::min(files_kept, count_in(held, machine));
        }
        for (const auto& [machine, member] : out_.members) {
            if (!member.removed && edits(member.role)) {
                out.editors.insert(machine);
            } else if (const auto counted = out_.counted(machine); counted > 0) {
                out.counted.emplace(machine, counted);
            }
        }
        out.held = std::move(held);
        out_.limits.push_back(std::make_shared<const Members::Limit>(std::move(out)));
    }

    /// A computer carries on in the library under the machine id it moves to,
    /// in the place of its own on the list (``MemberLog::move``): with its
    /// role, name, picture, addresses and admin key, and the one it left off
    /// the list, what it wrote counting as for a leave. Its key is all the
    /// say it needs, as for a leave. A removal of the one it left that it
    /// had not seen cancels it (``cancels``).
    void move(std::size_t i)
    {
        const auto& p = *parsed_[i];
        auto& effect = effects_[i];
        const auto& from = std::get<detail::Added>(p.added).from;
        const auto kept = number_of(p.envelope.body, "files_kept");
        const auto it = out_.members.find(from);
        if (it == out_.members.end()) {
            throw Refusal("from a machine id that is not a member");
        }
        auto& left = it->second;
        if (left.removed) {
            // By an entry it had not seen, that cancels it; but a join is none
            // such: its computer goes on under the id it joined by.
            if (const auto off = removed_by_.at(from); before(off, i) || parsed_[off]->kind == "join") {
                throw Refusal("from a machine id off the list");
            }
        }
        if (!holds_library(left.role)) {
            throw Refusal("a signage machine holds no library to be apart in");
        }
        effect.moved_from = from;
        if (left.removed) {
            return;
        }
        auto moved = left;
        moved.machine = p.machine;
        moved.by_move = true;
        moved.files_kept = edits(moved.role) ? k_all_files : 0;
        left.files_kept = kept_leaving(left, kept);
        left.removed = true;
        removed_by_.emplace(from, i);
        moved_to_.emplace(from, p.machine);
        moved_from_.emplace(p.machine, from);
        out_.members.emplace(p.machine, std::move(moved));
    }

    /// A computer joining under a new machine id leaves those of its ids on
    /// the list that its invite saw join.
    void join(std::size_t i)
    {
        const auto& p = *parsed_[i];
        auto& effect = effects_[i];
        const auto& added = std::get<detail::Added>(p.added);
        const auto& invite = added.invite;
        const auto by = standing(i, invite.admin, out_.admin, admin_ended_);
        if (by == Standing::None) {
            throw Refusal("its invite was not signed by the library's admin key");
        }
        effect.invite_signer = invite.admin;
        effect.joined_by = invite.invite.id;
        if (by == Standing::Provisional) {
            return;
        }
        auto joiner = added.computer;
        joiner.role = invite.invite.role;
        joiner.invite = invite.invite.id;
        // The ids of its computer its invite saw join: it leaves those on
        // the list, and of each keeps the change files the invite's maker had
        // (and any others built on), as it does where a leave or a removal it
        // had not seen took one off first. One it had not seen join stays
        // beside it.
        for (auto& [machine, old] : out_.members) {
            if (old.key != joiner.key || !invite.invite.seen.contains(machine)) {
                continue;
            }
            if (!old.removed) {
                old.removed = true;
                removed_by_.emplace(machine, i);
            } else if (before(removed_by_.at(machine), i)) {
                continue;
            }
            old.files_kept = std::min(old.files_kept, count_in(invite.invite.files, machine));
        }
        // A viewer or a signage machine from the start has no change files
        // that count.
        joiner.files_kept = edits(joiner.role) ? k_all_files : 0;
        joiner.has_edited = edits(joiner.role);
        joiner.joined = time_of(p.envelope.body);
        out_.members.emplace(joiner.machine, std::move(joiner));
        out_.invites_used.insert(invite.invite.id);
        out_.invites.erase(invite.invite.id);
    }

    Members& out_;
    const Entries& parsed_;
    const std::vector<Placed>& placed_;
    const Genuine& genuine_;
    const Cancelled& cancelled_;
    const Promotions& uncounted_;
    std::vector<Effect> effects_;
    std::set<std::size_t> counted_;
    /// Each key ended, and each machine id off the list: by which entry
    /// (for a machine id, the first: its leave, a removal, or its computer's
    /// join under another). Every member ``removed`` is in ``removed_by_``.
    std::map<crypto::PublicKey, std::size_t> admin_ended_;
    std::map<crypto::PublicKey, std::size_t> recovery_ended_;
    std::map<std::string, std::size_t> removed_by_;
    /// Each machine id a computer moved on from, and the one it moved to; and
    /// the other way round.
    std::map<std::string, std::string> moved_to_;
    std::map<std::string, std::string> moved_from_;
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

/// The list ``parsed`` resolves to, the entries in ``refused`` refused
/// already.
Members resolve_parsed(std::string_view library, const Entries& parsed, std::vector<Members::Refused> refused)
{
    Members base;
    base.library = std::string(library);
    base.refused = std::move(refused);
    std::vector<Placed> at;
    const auto in_order = order(parsed, at);
    base.heads = heads_of(parsed, in_order);
    {
        std::set<std::size_t> placed(in_order.begin(), in_order.end());
        for (std::size_t i = 0; i < parsed.size(); ++i) {
            if (!placed.contains(i)) {
                base.waiting.push_back({parsed[i]->machine, parsed[i]->sequence});
            }
        }
    }

    // What adds no computer is passed over from the start. Resolve, find what
    // changes of authority cancel (what was made apart from them), pass over
    // it, and resolve again, until nothing more is cancelled. What is cancelled
    // only grows, so this ends.
    const auto known = genuine(parsed, in_order, at);
    base.admins = known.admins;
    auto reasons = known.no_computer;
    Resolver::Cancelled cancelled;
    for (const auto& none : known.no_computer) {
        cancelled.insert(none.first);
    }
    Resolver::Promotions uncounted;
    bool settled = false;
    for (;;) {
        Members out = base;
        Resolver resolver(out, parsed, at, known, cancelled, uncounted);
        resolver.run(in_order);

        // The changes of authority, strongest first: where two cancel each
        // other, the stronger is reached first, and one cancelled cancels
        // nothing.
        std::vector<std::size_t> enders;
        for (const auto i : in_order) {
            if (const auto* e = resolver.effect(i); e != nullptr && e->ends_any()) {
                enders.push_back(i);
            }
        }
        std::ranges::sort(enders, [&](std::size_t a, std::size_t b) {
            return std::tie(resolver.effect(a)->rank, parsed[a]->machine, parsed[a]->sequence)
                   < std::tie(resolver.effect(b)->rank, parsed[b]->machine, parsed[b]->sequence);
        });
        Resolver::Cancelled more;
        for (const auto ei : enders) {
            if (more.contains(ei)) {
                continue;
            }
            const auto& e = *resolver.effect(ei);
            for (const auto vi : in_order) {
                const auto* v = resolver.effect(vi);
                if (v == nullptr || vi == ei || more.contains(vi) || before(at, vi, ei)
                    || !cancels(e, *parsed[vi], *v)) {
                    continue;
                }
                more.insert(vi);
                reasons.emplace(vi, cancelled_why(e));
            }
        }
        if (more.empty() && !settled) {
            // Which entries count is settled. How many files do goes by those
            // that do not, too: once more by them.
            settled = true;
            uncounted = resolver.uncounted_promotions(in_order);
            if (!uncounted.empty()) {
                continue;
            }
        }
        if (more.empty()) {
            for (auto& [i, why] : reasons) {
                resolver.refuse(i, std::move(why));
            }
            // A computer never let on the list changed nothing: no entry need
            // come after what it wrote.
            std::erase_if(out.heads, [&](const auto& head) { return out.find(head.first) == nullptr; });
            for (const auto& [machine, computer] : known.computers) {
                if (out.find(machine) == nullptr) {
                    out.never_on.emplace(machine, computer);
                }
            }
            return out;
        }
        cancelled.merge(more);
    }
}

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
        static_cast<Members&>(*read) = resolve_parsed(library, parsed, std::move(refused));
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
    const auto* member = list.find(target);
    // Signed with another key it would only be refused, as what follows it is.
    if (member == nullptr || list.admin != admin.public_key()) {
        return;
    }
    std::set<std::string> used;
    for (const auto& [machine, other] : list.members) {
        if (other.key == member->key && !other.invite.empty()) {
            used.insert(other.invite);
        }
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
    auto b = body("remove");
    b["target"] = std::string(target);
    b["held"] = held;
    write(b, {{k_signed_as_computer, &me_.key}, {k_signed_as_admin, &admin}});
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
