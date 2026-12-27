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
    void leave() { sync::MemberLog::leave(sync::files_here(store_, members())[machine_]); }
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
        auto out = sync::files_here(store_, list);
        if (const auto founder = std::ranges::find_if(list.members, [](const auto& m) { return m.second.founded; });
            out.empty() && founder != list.members.end()) {
            out.emplace(founder->first, 1);
        }
        return out;
    }

    sync::SyncStore& store_;
    std::string machine_;
};

/// An entry written by hand, as a computer bent on getting round the rules
/// could: ``seen`` whatever it likes, signed by ``signers``.
inline void write_member_entry(sync::SyncStore& store, const std::string& library, const sync::Identity& by,
                               std::int64_t sequence, nlohmann::json seen, const std::string& kind,
                               nlohmann::json fields,
                               std::vector<std::pair<std::string_view, const crypto::SigningKey*>> signers)
{
    nlohmann::json body{{"format", sync::k_member_format},
                        {"library", library},
                        {"machine", by.machine},
                        {"sequence", sequence},
                        {"seen", std::move(seen)},
                        {"time", "2026-01-01T00:00:00Z"},
                        {"kind", kind}};
    for (auto& [k, v] : fields.items()) {
        body[k] = v;
    }
    signers.insert(signers.begin(), {sync::k_signed_as_computer, &by.key});
    store.write(sync::Numbered::Members, by.machine, sequence, sync::seal(body, signers));
}

/// A store of member list entries held in memory, each read counted: one
/// entries are written to by the thousand without a disk.
class EntryStore final : public sync::SyncStore {
public:
    int member_reads = 0;

    std::vector<std::string> machines(sync::Numbered kind) override
    {
        std::vector<std::string> out;
        for (const auto& [name, text] : files_) {
            if (name.kind == kind && (out.empty() || out.back() != name.machine)) {
                out.push_back(name.machine);
            }
        }
        return out;
    }
    std::vector<std::int64_t> sequences(sync::Numbered kind, std::string_view machine) override
    {
        std::vector<std::int64_t> out;
        for (const auto& [name, text] : files_) {
            if (name.kind == kind && name.machine == machine) {
                out.push_back(name.sequence);
            }
        }
        return out;
    }
    std::string read(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        member_reads += kind == sync::Numbered::Members ? 1 : 0;
        return files_.at({kind, std::string(machine), sequence});
    }
    void write(sync::Numbered kind, std::string_view machine, std::int64_t sequence, std::string_view contents) override
    {
        files_.emplace(Name{kind, std::string(machine), sequence}, std::string(contents));
    }
    void set_aside(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        files_.erase({kind, std::string(machine), sequence});
    }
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
    struct Name {
        sync::Numbered kind;
        std::string machine;
        std::int64_t sequence = 0;
        friend auto operator<=>(const Name&, const Name&) = default;
    };
    std::map<Name, std::string> files_;
};

}  // namespace seventhslide::test
