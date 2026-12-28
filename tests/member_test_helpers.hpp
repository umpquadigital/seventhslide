#pragma once

// Computers joining and moving in a test, each under the machine id it has
// there (``sync::joined_id``, ``sync::moved_id``), a member log for one
// whose store holds all it has, and entries written by hand.

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// ``computer`` as it is once it joins by ``invite``.
inline sync::Identity joining(sync::Identity computer, const sync::SignedInvite& invite)
{
    computer.machine = sync::joined_id(invite.invite.proof, computer.key.public_key());
    return computer;
}

/// ``computer`` as it is once it moves from the machine id it has.
inline sync::Identity moving(sync::Identity computer)
{
    computer.machine = sync::moved_id(computer.machine, computer.key.public_key());
    return computer;
}

/// What the join entry of ``computer`` by ``invite`` says.
inline nlohmann::json join_fields(const sync::Identity& computer, const sync::SignedInvite& invite)
{
    return {{"computer", {{"machine", computer.machine}, {"key", computer.key.public_key().base64()}}},
            {"invite", invite.sealed}};
}

namespace detail {

/// A computer a test calls by a name, and the one-time key of the invites made
/// out to it.
struct NamedComputer {
    crypto::SigningKey key;
    crypto::SigningKey invited;
    std::string machine;
};

inline crypto::SigningKey key_for(const std::string& what)
{
    return *crypto::SigningKey::from_seed(crypto::sha256(what));
}

/// Held while any of what follows is looked at: a library's thread makes
/// invites too.
inline std::mutex& names_mutex()
{
    static std::mutex m;
    return m;
}

/// Those met so far, by machine id: the one-time key of each.
inline std::map<std::string, crypto::SigningKey>& invited_keys()
{
    static std::map<std::string, crypto::SigningKey> keys;
    return keys;
}

/// The admin keys this process's member logs made invites with.
inline std::map<std::string, crypto::SigningKey>& admin_keys()
{
    static std::map<std::string, crypto::SigningKey> keys;
    return keys;
}

/// Has ``made_for`` make invites that ``admin`` signed.
inline void remember_admin(const crypto::SigningKey& admin)
{
    const std::lock_guard lock(names_mutex());
    admin_keys().emplace(admin.public_key().base64(), admin);
}

inline const NamedComputer& named_computer(const std::string& name)
{
    const std::lock_guard lock(names_mutex());
    static std::map<std::string, NamedComputer> computers;
    if (const auto it = computers.find(name); it != computers.end()) {
        return it->second;
    }
    const auto key = key_for("computer " + name.substr(0, name.find('-')));
    // Two digits by its first letter, "church" being c and h: ids are in the
    // order of the names.
    char start[3];
    const int letter = name.empty() ? 0 : name.front() - 'a';
    const auto order = static_cast<unsigned>(letter < 3 ? 0x40 + letter : 0xd0 + letter) & 0xffU;
    std::snprintf(start, sizeof start, "%02x", order);
    for (int n = 0;; ++n) {
        const auto invited = key_for("invite " + std::to_string(n) + " " + name);
        const auto machine = name == "church" ? name : sync::joined_id(invited.public_key(), key.public_key());
        if (name == "church" || machine.starts_with(start)) {
            invited_keys().emplace(machine, invited);
            return computers.emplace(name, NamedComputer{key, invited, machine}).first->second;
        }
    }
}

}  // namespace detail

/// The machine id of the computer called ``name``: "church" is itself, having
/// founded its library; any other has the id it joins under. Ids are in the
/// order of the names' first letters.
inline std::string machine_of(const std::string& name) { return detail::named_computer(name).machine; }

/// The computer called ``name``, the same key each time. One called the same
/// up to a dash ("laptop-2") is that computer, joined by another invite.
inline sync::Identity named(const std::string& name, const std::string& computer = {})
{
    const auto& found = detail::named_computer(name);
    return {found.machine, computer.empty() ? name : computer, found.key};
}

/// The machine id the computer called ``name`` moves to from the one it has.
inline std::string moved_machine_of(const std::string& name) { return moving(named(name)).machine; }

/// ``invite`` as made for the computer called by a name with the machine id
/// ``machine``: with the one-time key it joins by. Any other's is as it was,
/// and so is one no ``MemberLog`` below made.
inline sync::SignedInvite made_for(const std::string& machine, sync::SignedInvite invite)
{
    const std::lock_guard lock(detail::names_mutex());
    const auto one_time = detail::invited_keys().find(machine);
    const auto admin = detail::admin_keys().find(invite.admin.base64());
    if (one_time == detail::invited_keys().end() || admin == detail::admin_keys().end()) {
        return invite;
    }
    invite.invite.proof = one_time->second.public_key();
    const nlohmann::json code{
        {"invite", sync::seal(invite.invite.to_json(), {{sync::k_signed_as_admin, &admin->second}})},
        {"secret", crypto::to_base64(one_time->second.seed())}};
    return sync::read_invite(code.dump());
}

/// Its entries say this computer has what is in its store; one with none of
/// it, the library as it was founded. A computer called by a name joins by an
/// invite as made for it.
class MemberLog : public sync::MemberLog {
public:
    MemberLog(sync::SyncStore& store, sync::Identity me, std::string library)
        : sync::MemberLog(store, me, std::move(library)), store_(store), machine_(me.machine)
    {
    }

    void set_role(std::string_view target, sync::Role role, const crypto::SigningKey& admin)
    {
        sync::MemberLog::set_role(target, role, held(), admin);
    }
    void remove(std::string_view target, const crypto::SigningKey& admin)
    {
        sync::MemberLog::remove(target, held(), admin);
    }
    void join(const sync::SignedInvite& invite) { sync::MemberLog::join(made_for(machine_, invite)); }
    void leave() { sync::MemberLog::leave(sync::files_here(store_, members(), {})[machine_]); }
    [[nodiscard]] std::string invite(sync::Role role, std::string_view expires, const crypto::SigningKey& admin,
                                     std::string_view name = {},
                                     const std::optional<sync::ComputerAddress>& from = std::nullopt)
    {
        detail::remember_admin(admin);
        return sync::MemberLog::invite(role, expires, held(), admin, name, from);
    }

private:
    [[nodiscard]] std::map<std::string, std::int64_t> held() const
    {
        const auto list = members();
        auto out = sync::files_here(store_, list, {});
        if (const auto founder = std::ranges::find_if(list.members, [](const auto& m) { return m.second.founded; });
            out.empty() && founder != list.members.end()) {
            out.emplace(founder->first, 1);
        }
        return out;
    }

    sync::SyncStore& store_;
    std::string machine_;
};

/// Where the member list entry of another computer that no read gets is, once a folder
/// is made there; ``members``: the folder of a store's entries.
inline std::filesystem::path unread_entry(const std::filesystem::path& members)
{
    return members / std::string(32, 'c') / ("0000000001-" + std::string(64, 'c') + ".json");
}

/// The computers with member list entries in ``store``.
inline std::vector<std::string> entry_machines(sync::SyncStore& store)
{
    std::vector<std::string> out;
    for (const auto& name : store.entries()) {
        if (out.empty() || out.back() != name.machine) {
            out.push_back(name.machine);
        }
    }
    return out;
}

/// What names those of ``machine`` in ``store``: of number ``sequence`` alone, when given.
inline std::vector<sync::EntryName> entries_of(sync::SyncStore& store, std::string_view machine,
                                               std::int64_t sequence = 0)
{
    auto out = store.entries();
    std::erase_if(out, [&](const auto& name) {
        return name.machine != machine || (sequence != 0 && name.sequence != sequence);
    });
    return out;
}

/// Their numbers, lowest first.
inline std::vector<std::int64_t> entry_numbers(sync::SyncStore& store, std::string_view machine)
{
    std::vector<std::int64_t> out;
    for (const auto& name : entries_of(store, machine)) {
        out.push_back(name.sequence);
    }
    return out;
}

/// The last number of each computer's in ``store``.
inline std::map<std::string, std::int64_t> last_entries(sync::SyncStore& store)
{
    std::map<std::string, std::int64_t> out;
    for (const auto& name : store.entries()) {
        out[name.machine] = name.sequence;
    }
    return out;
}

/// What names entry ``sequence`` of ``machine``, of which there is one.
inline std::string entry_digest(sync::SyncStore& store, std::string_view machine, std::int64_t sequence)
{
    const auto names = entries_of(store, machine, sequence);
    if (names.size() != 1) {
        throw std::runtime_error("not one entry of that number");
    }
    return names.front().digest;
}

inline std::string entry_text(sync::SyncStore& store, std::string_view machine, std::int64_t sequence)
{
    return store.read_entry({std::string(machine), sequence, entry_digest(store, machine, sequence)});
}

/// ``text``, an entry, written to ``store`` as it is.
inline void keep_entry(sync::SyncStore& store, const std::string& text)
{
    store.write_entry(sync::entry_name(text), text);
}

inline void set_entry_aside(sync::SyncStore& store, std::string_view machine, std::int64_t sequence)
{
    for (const auto& name : entries_of(store, machine, sequence)) {
        store.set_aside_entry(name);
    }
}

/// The entries of ``from`` that ``to`` has not, copied.
inline void copy_member_entries(sync::SyncStore& from, sync::SyncStore& to)
{
    const auto have = to.entries();
    for (const auto& name : from.entries()) {
        if (!std::ranges::binary_search(have, name)) {
            to.write_entry(name, from.read_entry(name));
        }
    }
}

/// The digests that ``seen`` stands for: each computer's last entry by its number, or
/// digests as they are. Of a number two entries here have, both; of one none has, a
/// digest nothing has. Of nothing at all, the founding.
inline std::vector<std::string> named_by_hand(sync::SyncStore& store, const nlohmann::json& seen)
{
    std::vector<std::string> out;
    if (seen.is_array()) {
        out = seen.get<std::vector<std::string>>();
    } else {
        for (const auto& [machine, number] : seen.items()) {
            const auto names = entries_of(store, machine, number.get<std::int64_t>());
            std::ranges::transform(names, std::back_inserter(out), &sync::EntryName::digest);
            if (names.empty()) {
                out.push_back(crypto::sha256_hex("nothing " + machine + " " + number.dump()));
            }
        }
    }
    for (const auto& one : out.empty() ? store.entries() : std::vector<sync::EntryName>()) {
        if (sync::unseal(store.read_entry(one), "entry").body.value("kind", "") == "found") {
            out.push_back(one.digest);
        }
    }
    return out;
}

/// An entry written by hand, as a computer bent on getting round the rules
/// could: having ``seen`` whatever it likes (``named_by_hand``), signed by ``signers``. It
/// names the one before it of its computer's too, where that does not.
inline std::string member_entry(sync::SyncStore& store, const std::string& library, const sync::Identity& by,
                                std::int64_t sequence, const nlohmann::json& seen, const std::string& kind,
                                const nlohmann::json& fields,
                                std::vector<std::pair<std::string_view, const crypto::SigningKey*>> signers)
{
    std::vector<std::string> named;
    const auto name = [&](const std::vector<std::string>& digests) {
        for (const auto& digest : digests) {
            if (std::ranges::find(named, digest) == named.end()) {
                named.push_back(digest);
            }
        }
    };
    if (sequence == 1 || !seen.empty()) {
        name(named_by_hand(store, seen));
    }
    const auto before = sequence > 1 ? named_by_hand(store, {{by.machine, sequence - 1}}) : std::vector<std::string>();
    if (std::ranges::find_first_of(named, before) == named.end()) {
        name(before);
    }
    if (kind == "join") {
        // What its invite had seen, whether or not that is one to join by.
        const auto invite = fields.at("invite").get<std::string>();
        const auto body = nlohmann::json::parse(invite.substr(invite.find('\n') + 1), nullptr, false);
        if (body.is_object()) {
            name(body.value("seen", std::vector<std::string>()));
        }
    }
    nlohmann::json body{{"format", sync::k_member_format},
                        {"library", library},
                        {"machine", by.machine},
                        {"sequence", sequence},
                        {"seen", kind == "found" ? std::vector<std::string>() : std::move(named)},
                        {"time", "2026-01-01T00:00:00Z"},
                        {"kind", kind}};
    for (const auto& [k, v] : fields.items()) {
        body[k] = v;
    }
    signers.insert(signers.begin(), {sync::k_signed_as_computer, &by.key});
    return sync::seal_entry(std::move(body), signers);
}

/// ``member_entry``, into ``store``.
inline void write_member_entry(sync::SyncStore& store, const std::string& library, const sync::Identity& by,
                               std::int64_t sequence, const nlohmann::json& seen, const std::string& kind,
                               const nlohmann::json& fields,
                               std::vector<std::pair<std::string_view, const crypto::SigningKey*>> signers)
{
    keep_entry(store, member_entry(store, library, by, sequence, seen, kind, fields, std::move(signers)));
}

/// A store of member list entries held in memory, each read counted: one
/// entries are written to by the thousand without a disk.
class EntryStore final : public sync::SyncStore {
public:
    int member_reads = 0;

    std::vector<sync::EntryName> entries() override
    {
        std::vector<sync::EntryName> out;
        for (const auto& [name, text] : files_) {
            out.push_back(name);
        }
        return out;
    }
    std::string read_entry(const sync::EntryName& name) override
    {
        ++member_reads;
        return files_.at(name);
    }
    void write_entry(const sync::EntryName& name, std::string_view contents) override
    {
        files_.emplace(name, std::string(contents));
    }
    void replace_entry(const sync::EntryName& name, std::string_view contents) override
    {
        files_.insert_or_assign(name, std::string(contents));
    }
    void set_aside_entry(const sync::EntryName& name) override { files_.erase(name); }

    std::vector<std::string> machines(sync::Numbered) override { return {}; }
    std::vector<std::int64_t> sequences(sync::Numbered, std::string_view) override { return {}; }
    std::string read(sync::Numbered, std::string_view, std::int64_t) override { throw std::runtime_error("none"); }
    void write(sync::Numbered, std::string_view, std::int64_t, std::string_view) override {}
    void set_aside(sync::Numbered, std::string_view, std::int64_t) override {}
    void set_aside_snapshot(const sync::SnapshotName&) override {}
    void drop_changes_through(std::string_view, std::int64_t) override {}
    std::int64_t dropped_through(std::string_view) override { return 0; }
    std::vector<sync::SnapshotName> snapshots() override { return {}; }
    std::string read_snapshot(const sync::SnapshotName&) override { throw std::runtime_error("none"); }
    void write_snapshot(const sync::SnapshotName&, std::string_view) override {}
    bool remove_snapshot(const sync::SnapshotName&) override { return true; }
    std::vector<sync::PartFile> parts() override { return {}; }
    bool keep_part(std::string_view) override { return false; }
    std::string read_part(std::string_view) override { throw std::runtime_error("none"); }
    void write_part(std::string_view, std::string_view) override {}
    bool remove_part(std::string_view, std::filesystem::file_time_type) override { return true; }
    void set_aside_part(std::string_view) override {}
    std::vector<std::string> admin_keys() override { return {}; }
    std::string read_admin_key(std::string_view) override { throw std::runtime_error("none"); }
    void write_admin_key(std::string_view, std::string_view) override {}

private:
    std::map<sync::EntryName, std::string> files_;
};

}  // namespace seventhslide::test
