// The member list (member_list.hpp), the gate (gate.hpp), the admin key
// (admin_key.hpp) and the signed envelope (envelope.hpp): who belongs to a
// synced library, what each may do, and how that is checked.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/sync/admin_key.hpp>
#include <seventhslide/sync/change_file.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/sync/snapshot.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "member_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using nlohmann::json;
using seventhslide::crypto::SigningKey;
using seventhslide::sync::FolderStore;
using seventhslide::sync::Gate;
using seventhslide::sync::Identity;
using seventhslide::sync::k_signed_as_admin;
using seventhslide::sync::k_signed_as_computer;
using seventhslide::sync::Members;
using seventhslide::sync::Numbered;
using seventhslide::sync::read_invite;
using seventhslide::sync::read_members;
using seventhslide::sync::Role;
using seventhslide::sync::seal;
using seventhslide::sync::StoreUnreadable;
using seventhslide::sync::unseal;
using seventhslide::test::joining;
using seventhslide::test::MemberLog;
using seventhslide::test::moving;

namespace {

const std::string k_library = "0123456789abcdef0123456789abcdef";
constexpr const char* k_passphrase = "lilies of the field";
constexpr const char* k_expires = "2999-01-01T00:00:00Z";
constexpr const char* k_expired = "2000-01-01T00:00:00Z";
constexpr auto k_quick = seventhslide::crypto::k_box_params_quick;

Identity who(const std::string& machine)
{
    return {machine, machine, SigningKey::generate()};
}

/// ``computer`` joins by ``invite``, and is under the machine id that gives it
/// from then on.
void join(seventhslide::sync::SyncStore& store, Identity& computer, const seventhslide::sync::SignedInvite& invite)
{
    computer = joining(std::move(computer), invite);
    MemberLog(store, computer, k_library).join(invite);
}

/// ``invite`` with another one-time key, one it is ``wanted`` with: the machine
/// ids it gives are others then. Of two entries neither of whose writers had
/// seen the other's, that of the lower id is placed first.
template <typename Wanted>
seventhslide::sync::SignedInvite one_with(seventhslide::sync::SignedInvite invite, const SigningKey& admin,
                                          const Wanted& wanted)
{
    while (!wanted(invite)) {
        invite = read_invite(seventhslide::sync::invite_code(invite.invite, admin));
    }
    return invite;
}

/// A store with a founded library in it, the admin key in hand.
struct Founded {
    seventhslide::test::TempDir dir{(seventhslide::test::ensure_qt_application(),
                                     seventhslide::test::TempDir{})};
    FolderStore store{dir.path / "sync"};
    Identity church{who("church")};
    MemberLog log{store, church, k_library};
    MemberLog::Founded founded{log.found(k_passphrase, k_quick)};

    const SigningKey& admin() { return founded.admin; }
    Members members() { return log.members(); }
    /// ``computer`` joins as ``role``, writing into this store as the link
    /// would deliver its entry.
    void admit(Identity& computer, Role role = Role::Editor) { join(store, computer, invited(role)); }
    /// A code for ``role``.
    seventhslide::sync::SignedInvite invited(Role role = Role::Editor)
    {
        return read_invite(log.invite(role, k_expires, admin()));
    }
    /// ``machine`` has written ``n`` change files so far.
    void wrote(const std::string& machine, int n)
    {
        const auto have = store.sequences(Numbered::Changes, machine);
        for (int i = have.empty() ? 1 : static_cast<int>(have.back()) + 1; i <= n; ++i) {
            store.write(Numbered::Changes, machine, i, "{}");
        }
    }
};

/// An entry written by hand, as a computer bent on getting round the rules
/// could: ``seen`` whatever it likes, signed by ``signers``.
void write_entry(seventhslide::sync::SyncStore& store, const Identity& by, std::int64_t sequence, json seen,
                 const std::string& kind, json fields,
                 std::vector<std::pair<std::string_view, const SigningKey*>> signers)
{
    json body{{"format", seventhslide::sync::k_member_format},
              {"library", k_library},
              {"machine", by.machine},
              {"sequence", sequence},
              {"seen", std::move(seen)},
              {"time", "2026-01-01T00:00:00Z"},
              {"kind", kind}};
    for (auto& [k, v] : fields.items()) {
        body[k] = v;
    }
    signers.insert(signers.begin(), {k_signed_as_computer, &by.key});
    store.write(Numbered::Members, by.machine, sequence, seal(body, signers));
}

/// A move of ``from``'s, to the id that follows it, written by hand.
void write_move(seventhslide::sync::SyncStore& store, const Identity& from, json seen, std::int64_t kept = 0)
{
    const auto to = moving(from);
    write_entry(store, to, 1, std::move(seen), "move",
                {{"computer", {{"machine", to.machine}, {"key", to.key.public_key().base64()}, {"name", "x"}}},
                 {"from", from.machine},
                 {"files_kept", kept}},
                {});
}

/// ``computer`` joins by ``invite``, written by hand: as if before any other
/// had, or as if having seen ``seen``.
void join_by_hand(seventhslide::sync::SyncStore& store, Identity& computer,
                  const seventhslide::sync::SignedInvite& invite, json seen = nullptr)
{
    computer = joining(std::move(computer), invite);
    write_entry(store, computer, 1, seen.is_null() ? json(invite.invite.seen) : std::move(seen), "join",
                seventhslide::test::join_fields(computer, invite),
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
}

/// What ``store`` has of each computer's entries: a ``seen`` as of now.
json seen_in(FolderStore& store, const std::string& except)
{
    json out = json::object();
    for (const auto& [machine, last] : read_members(store, k_library).heads) {
        if (machine != except) {
            out[machine] = last;
        }
    }
    return out;
}

/// The refused and waiting entries, for a failing test to say.
std::string describe(const Members& m)
{
    std::string out;
    for (const auto& r : m.refused) {
        out += r.machine + ":" + std::to_string(r.sequence) + " refused: " + r.why + "\n";
    }
    for (const auto& w : m.waiting) {
        out += w.machine + ":" + std::to_string(w.sequence) + " waiting\n";
    }
    return out;
}

/// Whether a refused entry of ``machine``'s gives a reason containing ``why``.
bool refused_for(const Members& m, const std::string& machine, const std::string& why)
{
    return std::ranges::any_of(m.refused, [&](const Members::Refused& r) {
        return r.machine == machine && r.why.find(why) != std::string::npos;
    });
}

/// ``computer`` says its name a few times: what it writes after that is placed
/// after what others wrote apart from it meanwhile.
void rename_often(seventhslide::sync::SyncStore& store, const Identity& computer)
{
    for (int i = 0; i < 8; ++i) {
        MemberLog(store, computer, k_library).rename(computer.computer);
    }
}

/// Every entry of ``from`` copied into ``to``, as the link would.
void copy_entries(FolderStore& from, FolderStore& to)
{
    for (const auto& machine : from.machines(Numbered::Members)) {
        const auto have = to.sequences(Numbered::Members, machine);
        for (const auto n : from.sequences(Numbered::Members, machine)) {
            if (std::ranges::find(have, n) == have.end()) {
                to.write(Numbered::Members, machine, n, from.read(Numbered::Members, machine, n));
            }
        }
    }
}

/// The entries of ``from`` that ``to`` lacks, taken as the link takes them:
/// each let in by the list ``to`` has then, asked for again while others come.
void take_entries(FolderStore& from, FolderStore& to)
{
    for (bool took = true; took;) {
        took = false;
        for (const auto& machine : from.machines(Numbered::Members)) {
            const auto have = to.sequences(Numbered::Members, machine);
            for (const auto n : from.sequences(Numbered::Members, machine)) {
                if (std::ranges::find(have, n) != have.end()) {
                    continue;
                }
                const auto text = from.read(Numbered::Members, machine, n);
                try {
                    Gate(read_members(to, k_library)).member_entry(machine, n, text);
                } catch (const seventhslide::sync::NotYet&) {
                    continue;
                }
                to.write(Numbered::Members, machine, n, text);
                took = true;
            }
        }
    }
}

/// Every entry of ``from`` copied into ``to`` the other way round: the
/// computers last to first, the newest of each first, the list read after
/// each, as a link fetching them out of turn would leave it.
void copy_entries_backwards(FolderStore& from, FolderStore& to)
{
    auto machines = from.machines(Numbered::Members);
    std::ranges::reverse(machines);
    for (const auto& machine : machines) {
        auto numbers = from.sequences(Numbered::Members, machine);
        std::ranges::reverse(numbers);
        const auto have = to.sequences(Numbered::Members, machine);
        for (const auto n : numbers) {
            if (std::ranges::find(have, n) == have.end()) {
                to.write(Numbered::Members, machine, n, from.read(Numbered::Members, machine, n));
                (void)read_members(to, k_library);
            }
        }
    }
}

/// The list ``from`` resolves to, as two other computers have it: one given
/// the entries in order, the other the other way round.
void check_everywhere(FolderStore& from)
{
    seventhslide::test::TempDir dir;
    FolderStore in_order(dir.path / "in_order");
    FolderStore backwards(dir.path / "backwards");
    copy_entries(from, in_order);
    copy_entries_backwards(from, backwards);
    const auto here = read_members(from, k_library);
    for (auto* store : {&in_order, &backwards}) {
        const auto there = read_members(*store, k_library);
        INFO(describe(there));
        CHECK(there.refused.size() == here.refused.size());
        CHECK(there.waiting.empty());
        CHECK(there.members == here.members);
        CHECK(there.never_on == here.never_on);
        CHECK(std::ranges::equal(there.limits, here.limits, [](const auto& a, const auto& b) { return *a == *b; }));
    }
}

}  // namespace

TEST_CASE("Founding a library makes its first editor, its admin key and its recovery code",
          "[sync][members]")
{
    Founded f;
    const auto m = f.members();
    REQUIRE(m.founded());
    CHECK(m.library == k_library);
    CHECK(*m.admin == f.admin().public_key());
    CHECK(m.size_limit == 0);
    CHECK(m.refused.empty());
    REQUIRE(m.members.size() == 1);
    const auto* church = m.find("church");
    REQUIRE(church != nullptr);
    CHECK(church->key == f.church.key.public_key());
    CHECK(church->name == "church");
    CHECK(church->role == Role::Editor);
    CHECK_FALSE(church->removed);
    CHECK(m.may_write("church"));
    CHECK(m.may_have_written("church", 1000));
    CHECK_FALSE(m.may_write("nobody"));

    // The locked admin key is in the store under the key's fingerprint.
    CHECK(f.store.admin_keys() == std::vector<std::string>{f.admin().public_key().fingerprint()});

    // The recovery code is 13 groups of four, and is the recovery key.
    CHECK(f.founded.recovery_code.size() == 52 + 12);
    CHECK(std::ranges::count(f.founded.recovery_code, '-') == 12);
    const auto recovery = seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    REQUIRE(recovery.has_value());
    CHECK(recovery->public_key() == *m.recovery);
    // As typed: lower case, the dashes left out.
    std::string typed;
    for (const char c : f.founded.recovery_code) {
        if (c != '-') {
            typed.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    CHECK(seventhslide::sync::key_from_recovery_code(typed) == recovery);
    CHECK_FALSE(seventhslide::sync::key_from_recovery_code("ABCD-EFGH").has_value());

    SECTION("founded once")
    {
        CHECK_THROWS_AS(f.log.found(k_passphrase, k_quick), std::logic_error);
    }
    SECTION("a short password is refused before anything is written")
    {
        seventhslide::test::TempDir dir;
        FolderStore store(dir.path / "sync");
        MemberLog log(store, who("pc"), k_library);
        CHECK_THROWS_WITH(log.found("church1", k_quick), ContainsSubstring("12 characters"));
        CHECK(store.admin_keys().empty());
        CHECK(store.machines(Numbered::Members).empty());
        CHECK(seventhslide::sync::passphrase_problem("  lilies of the field  ") == std::nullopt);
        CHECK(seventhslide::sync::passphrase_problem("    short     ").has_value());
    }
}

using seventhslide::test::Fault;
using seventhslide::test::FaultStore;
using seventhslide::test::StoreOp;

TEST_CASE("The member list is read once, and again only for an entry that came", "[sync][members]")
{
    // Written through one store and read through another on the same
    // folder, as the link and a library's own thread each have one.
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FolderStore writer(dir.path / "sync");
    FaultStore reader(dir.path / "sync");
    const auto member_reads = [&] { return reader.plan().calls(StoreOp::Read, "members/"); };
    MemberLog log(writer, who("church"), k_library);
    const auto founded = log.found(k_passphrase, k_quick);

    CHECK(read_members(reader, k_library).founded());
    CHECK(member_reads() == 1);
    // Nothing new: no entry read again, nor its signature checked.
    CHECK(read_members(reader, k_library).founded());
    CHECK(member_reads() == 1);

    // A computer joins: its entry and the one saying the invite was made, alone, are read.
    auto laptop = who("laptop");
    join(writer, laptop, read_invite(log.invite(Role::Editor, k_expires, founded.admin)));
    const auto joined = read_members(reader, k_library);
    REQUIRE(joined.find(laptop.machine) != nullptr);
    CHECK(joined.find(laptop.machine)->role == Role::Editor);
    CHECK(member_reads() == 3);

    // One set aside is gone from the list, with nothing read.
    writer.set_aside(Numbered::Members, laptop.machine, 1);
    CHECK(read_members(reader, k_library).find(laptop.machine) == nullptr);
    CHECK(member_reads() == 3);
}

// A gate asks on the window's thread; reading the files is refresh's alone,
// off it, and each file is read once.
TEST_CASE("Vouches reads the store only when refreshed, each file once", "[sync][members]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FaultStore store(dir.path / "sync");
    const auto change_reads = [&] { return store.plan().calls(StoreOp::Read, "changes/"); };
    seventhslide::sync::Vouches vouches(store);
    store.write(Numbered::Changes, "church", 1, "not a change file");

    CHECK(vouches.up_to("laptop", Members{}) == 0);
    CHECK(change_reads() == 0);
    vouches.refresh();
    CHECK(change_reads() == 1);
    vouches.refresh();
    CHECK(vouches.up_to("laptop", Members{}) == 0);
    CHECK(change_reads() == 1);

    // One just stored is read alone, with no listing of the store; and not
    // again by the next refresh.
    store.write(Numbered::Changes, "church", 2, "not a change file either");
    const int listed = store.plan().calls(StoreOp::Machines);
    vouches.stored("church", 2);
    CHECK(change_reads() == 2);
    CHECK(store.plan().calls(StoreOp::Machines) == listed);
    vouches.refresh();
    CHECK(change_reads() == 2);
}

// A file that could not be read is read again at the next refresh: it was
// there all along, and may vouch for what a gate waits on.
TEST_CASE("Vouches reads again a file it could not read", "[sync][members]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FaultStore store(dir.path / "sync");
    const auto change_reads = [&] { return store.plan().calls(StoreOp::Read, "changes/"); };
    seventhslide::sync::Vouches vouches(store);
    store.write(Numbered::Changes, "church", 1, "not a change file");
    {
        const auto unreadable = store.plan().scoped(
            {.ops = {StoreOp::Read}, .under = "changes/church/1", .fault = Fault::Unreadable});
        vouches.refresh();
        CHECK(change_reads() == 1);
        CHECK(store.plan().fired(unreadable.ids().front()) == 1);
    }
    vouches.refresh();
    CHECK(change_reads() == 2);
    // Read now: not again.
    vouches.refresh();
    CHECK(change_reads() == 2);
}

TEST_CASE("The admin key unlocks with the password alone", "[sync][members]")
{
    Founded f;
    const auto unlocked = f.log.unlock_admin(k_passphrase);
    REQUIRE(unlocked.has_value());
    CHECK(*unlocked == f.admin());
    CHECK_FALSE(f.log.unlock_admin("lilies of the fields").has_value());

    SECTION("a computer without the locked key")
    {
        seventhslide::test::TempDir dir;
        FolderStore store(dir.path / "sync");
        copy_entries(f.store, store);
        MemberLog log(store, who("viewer"), k_library);
        CHECK_THROWS_WITH(log.unlock_admin(k_passphrase), ContainsSubstring("holds no copy"));
    }
    SECTION("a damaged locked key is told from a wrong password")
    {
        // Another key locked under the password, under the admin key's name
        // and signed by it.
        const auto other = SigningKey::generate();
        auto locked = seventhslide::sync::lock_admin_key(other, k_passphrase, k_quick);
        locked.admin = f.admin().public_key();
        std::ofstream(f.dir.path / "sync" / "admin_keys"
                      / (f.admin().public_key().fingerprint() + ".json"))
            << seventhslide::sync::seal_admin_key(locked, f.admin());
        CHECK_THROWS_WITH(f.log.unlock_admin(k_passphrase), ContainsSubstring("damaged"));
    }
    SECTION("a locked key the admin key did not sign is damaged")
    {
        std::ofstream(f.dir.path / "sync" / "admin_keys"
                      / (f.admin().public_key().fingerprint() + ".json"))
            << seventhslide::sync::lock_admin_key(f.admin(), k_passphrase, k_quick).to_json().dump();
        CHECK_THROWS_WITH(f.log.unlock_admin(k_passphrase), ContainsSubstring("damaged"));
    }
}

TEST_CASE("An invite admits a computer as the role it names", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    const auto m = f.members();
    CHECK(m.refused.empty());
    REQUIRE(m.members.size() == 3);
    CHECK(m.find(laptop.machine)->role == Role::Editor);
    CHECK(m.find(laptop.machine)->key == laptop.key.public_key());
    CHECK(m.find(pew.machine)->role == Role::Viewer);
    CHECK(m.may_write(laptop.machine));
    CHECK_FALSE(m.may_write(pew.machine));
    CHECK_FALSE(m.may_have_written(pew.machine, 1));
    // When each joined, as its join entry says; the first, when it founded it.
    for (const auto& machine : {f.church.machine, laptop.machine, pew.machine}) {
        const auto& joined = m.find(machine)->joined;
        CHECK(joined.size() == 20);
        CHECK(joined <= seventhslide::sync::now_utc());
    }
    CHECK(m.find("church")->founded);
    CHECK_FALSE(m.find(laptop.machine)->founded);
    CHECK_FALSE(m.find(pew.machine)->founded);

    SECTION("the invite as a code")
    {
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        const auto invite = read_invite(code);
        CHECK(invite.invite.library == k_library);
        CHECK(invite.invite.role == Role::Editor);
        CHECK(invite.invite.expires == k_expires);
        CHECK(invite.invite.id.size() == 16);
        CHECK(invite.admin == f.admin().public_key());
        CHECK(code != f.log.invite(Role::Editor, k_expires, f.admin()));  // its own id
        CHECK_THROWS_WITH(read_invite("not a code"), ContainsSubstring("not an invite"));
        CHECK_THROWS_WITH(read_invite(seventhslide::crypto::to_base64("{}")),
                          ContainsSubstring("not an invite"));
        // The code holds a one-time key; what a join entry carries does not.
        CHECK(invite.secret.has_value());
        CHECK(invite.secret->public_key() == invite.invite.proof);
        CHECK_FALSE(read_invite(invite.sealed).secret.has_value());
        CHECK(invite.sealed.find(seventhslide::crypto::to_base64(invite.secret->seed())) == std::string::npos);
    }
    SECTION("an invite names a viewer that takes connections, one with the admin key too")
    {
        auto server = who("server");
        f.admit(server, Role::Viewer);
        f.log.set_key_holder(server.machine, true, f.admin());
        MemberLog(f.store, server, k_library).set_addresses({"church.example.org:7433"});
        const auto invite = f.invited();
        REQUIRE(invite.invite.through.size() == 1);
        CHECK(invite.invite.through[0].machine == server.machine);
        CHECK(invite.invite.through[0].key == server.key.public_key());
        CHECK(invite.invite.through[0].addresses == std::vector<std::string>{"church.example.org:7433"});
        CHECK(f.members().find(server.machine)->role == Role::Viewer);
        CHECK(f.members().find(server.machine)->holds_admin_key);
        // It holds the library, and writes none of it.
        CHECK_FALSE(f.members().may_write(server.machine));
        CHECK_FALSE(f.members().may_have_written(server.machine, 1));
    }
    SECTION("an expired invite, and one for another library")
    {
        const auto code = f.log.invite(Role::Editor, k_expired, f.admin());
        auto late = who("late");
        CHECK_THROWS_WITH(join(f.store, late, read_invite(code)), ContainsSubstring("expired"));
        MemberLog other(f.store, who("other"), "ffffffffffffffffffffffffffffffff");
        CHECK_THROWS_WITH(other.join(f.invited()),
                          ContainsSubstring("another library"));
        CHECK(f.members().members.size() == 3);
    }
    SECTION("an invite not signed by the admin key admits nobody")
    {
        seventhslide::sync::Invite forged;
        forged.library = k_library;
        forged.expires = k_expires;
        forged.id = "0000000000000000";
        forged.founding = f.members().founding;
        const auto code = seventhslide::sync::invite_code(forged, SigningKey::generate());
        auto intruder = who("intruder");
        join(f.store, intruder, read_invite(code));
        const auto after = f.members();
        CHECK(after.find(intruder.machine) == nullptr);
        REQUIRE(after.refused.size() == 1);
        CHECK(after.refused[0].machine == intruder.machine);
        CHECK_THAT(after.refused[0].why, ContainsSubstring("admin key"));
    }
    SECTION("under the machine id its invite gives it, and no other")
    {
        const auto invite = f.invited();
        const auto again = joining(laptop, invite);
        CHECK_THROWS_AS(MemberLog(f.store, laptop, k_library).join(invite), std::logic_error);
        // Cut off, and tried again: its entry is there, and stands.
        MemberLog(f.store, again, k_library).join(invite);
        MemberLog(f.store, again, k_library).join(invite);
        CHECK(f.store.sequences(Numbered::Members, again.machine) == std::vector<std::int64_t>{1});
        CHECK(f.members().refused.empty());
        CHECK(f.members().may_write(again.machine));
    }
}

TEST_CASE("A join written before its computer had the list comes after what the invite saw",
          "[sync][members]")
{
    // The founder's id sorts after any joining computer's, and the password
    // changed before the invite: the join must still come after both.
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FolderStore church_store{dir.path / "church"};
    const auto church = who("zz-church");
    MemberLog church_log{church_store, church, k_library};
    const auto founded = church_log.found(k_passphrase, k_quick);
    const auto changed = church_log.replace_admin("consider the ravens now", founded.admin, k_quick);
    const auto code = church_log.invite(Role::Editor, k_expires, changed.admin);
    CHECK(read_invite(code).invite.seen == std::map<std::string, std::int64_t>{{church.machine, 2}});

    // The laptop writes its join into a store with nothing else in it yet.
    FolderStore laptop_store{dir.path / "laptop"};
    auto laptop = who("laptop");
    join(laptop_store, laptop, read_invite(code));
    {
        const auto alone = read_members(laptop_store, k_library);
        CHECK_FALSE(alone.founded());
        REQUIRE(alone.waiting.size() == 1);  // for what the invite saw
    }
    copy_entries(church_store, laptop_store);
    copy_entries(laptop_store, church_store);
    for (auto* store : {&church_store, &laptop_store}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.waiting.empty());
        REQUIRE(m.find(laptop.machine) != nullptr);
        CHECK(m.find(laptop.machine)->role == Role::Editor);
    }
}

TEST_CASE("A computer takes itself off the list, viewer or editor, its work kept",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    f.wrote(laptop.machine, 3);
    MemberLog(f.store, laptop, k_library).leave();
    MemberLog(f.store, pew, k_library).leave();
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find(laptop.machine)->removed);
    CHECK(m.find(laptop.machine)->files_kept == 3);
    CHECK(m.find(pew.machine)->removed);
    CHECK(m.may_have_written(laptop.machine, 3));
    CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    // Once off, it leaves no second time.
    CHECK_THROWS(MemberLog(f.store, laptop, k_library).leave());
    // No other computer can take one off in its name: the entry must be
    // signed by the computer that leaves.
    auto office = who("office");
    f.admit(office);
    const Identity forged{office.machine, office.machine, SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, office.machine), "leave", json{{"files_kept", 0}}, {});
    const auto after = f.members();
    CHECK_FALSE(after.find(office.machine)->removed);
    CHECK(refused_for(after, office.machine, "not that computer's"));
}

TEST_CASE("A computer gives itself a new name on the list, viewer or editor, and no other can",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    MemberLog(f.store, laptop, k_library).rename("Pastor's Laptop");
    MemberLog(f.store, pew, k_library).rename("Stage Display");
    MemberLog(f.store, laptop, k_library).rename("Pastor's Laptop (2)");
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    // The later of its names counts; nothing else about it changes.
    CHECK(m.find(laptop.machine)->name == "Pastor's Laptop (2)");
    CHECK(m.find(laptop.machine)->role == Role::Editor);
    CHECK(m.find(pew.machine)->name == "Stage Display");
    CHECK(m.find(pew.machine)->role == Role::Viewer);

    // No other computer can rename one: the entry must be signed by the
    // computer it names, which is the computer that wrote it.
    auto office = who("office");
    f.admit(office);
    const Identity forged{office.machine, office.machine, SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, office.machine), "name", json{{"name", "Mine"}}, {});
    const auto after = f.members();
    CHECK(after.find(office.machine)->name == "office");
    CHECK(refused_for(after, office.machine, "not that computer's"));

    // Off the list, it names itself no more.
    MemberLog(f.store, laptop, k_library).leave();
    CHECK_THROWS(MemberLog(f.store, laptop, k_library).rename("Gone"));
}

TEST_CASE("A name no computer may go by is refused on the list, and a computer joining by one is let in unnamed",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    MemberLog(f.store, pew, k_library).rename("Stage Display");
    // A terminal's escape, a line break, a name past the longest: each
    // refused, and the name before stands.
    const std::vector<std::string> bad{"\x1b]52;c;cm0gLXJmIH4K\x07", "Stage\nDisplay",
                                       std::string(seventhslide::sync::k_longest_computer_name + 1, 'a')};
    std::int64_t sequence = 2;
    for (const auto& name : bad) {
        write_entry(f.store, pew, ++sequence, seen_in(f.store, pew.machine), "name", json{{"name", name}}, {});
    }
    const auto m = f.members();
    CHECK(m.find(pew.machine)->name == "Stage Display");
    CHECK(std::ranges::count_if(m.refused, [&](const Members::Refused& r) {
              return r.machine == pew.machine
                     && std::string_view(r.why).find("not one a computer may go by") != std::string_view::npos;
          }) == 3);
    CHECK_THROWS_AS(MemberLog(f.store, pew, k_library).rename(bad.front()), std::invalid_argument);
    CHECK_NOTHROW(MemberLog(f.store, pew, k_library).rename(std::string(seventhslide::sync::k_longest_computer_name, 'a')));

    // One joining by such a name is let in, under none.
    auto laptop = who("laptop");
    const auto invite = f.invited();
    laptop = joining(laptop, invite);
    write_entry(f.store, laptop, 1, json(invite.invite.seen), "join",
                {{"computer",
                  {{"machine", laptop.machine}, {"key", laptop.key.public_key().base64()}, {"name", bad.front()}}},
                 {"invite", invite.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    const auto joined = f.members();
    INFO(describe(joined));
    REQUIRE(joined.find(laptop.machine) != nullptr);
    CHECK(joined.find(laptop.machine)->name.empty());
    // A computer writes its own name as it may go by it.
    Identity office{"office", "Office\x1b[2J", SigningKey::generate()};
    f.admit(office);
    REQUIRE(f.members().find(office.machine) != nullptr);
    CHECK(f.members().find(office.machine)->name == "Office[2J");
}

TEST_CASE("A locked admin key that the admin key did not sign is refused, and admin work goes on with the real one",
          "[sync][members]")
{
    Founded f;
    const auto fingerprint = f.admin().public_key().fingerprint();
    // Boxes under the admin key's name, of another key sealed under another
    // password: unsigned, and signed by another key.
    auto forged = seventhslide::sync::lock_admin_key(SigningKey::generate(), "another password", k_quick);
    forged.admin = f.admin().public_key();
    const auto other = SigningKey::generate();
    const std::vector<std::string> forgeries{forged.to_json().dump(), seventhslide::sync::seal_admin_key(forged, other),
                                             seal(forged.to_json(), {{k_signed_as_computer, &f.church.key}})};

    // A computer that holds none yet takes only the real one.
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    copy_entries(f.store, store);
    const Gate gate(read_members(store, k_library));
    for (const auto& text : forgeries) {
        CHECK_THROWS_WITH(gate.admin_key(fingerprint, text), ContainsSubstring("signed by the key it locks"));
    }
    const auto real = f.store.read_admin_key(fingerprint);
    REQUIRE_NOTHROW(gate.admin_key(fingerprint, real));
    store.write_admin_key(fingerprint, real);
    const auto unlocked = MemberLog(store, who("laptop"), k_library).unlock_admin(k_passphrase);
    REQUIRE(unlocked.has_value());
    CHECK(*unlocked == f.admin());
}

TEST_CASE("A member says where it takes connections, and invites name each that does",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto hall = who("hall");
    auto stage = who("stage");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(hall);
    f.admit(stage);
    f.admit(pew, Role::Viewer);
    auto server = who("server");
    f.admit(server, Role::Viewer);
    MemberLog(f.store, server, k_library).set_addresses({"church.example.org:7433"});
    // No password: a computer says this of itself alone.
    MemberLog(f.store, laptop, k_library).set_addresses({"192.168.1.20:8766"});
    MemberLog(f.store, hall, k_library).set_addresses({"192.168.1.30:8766", "[fd00::30]:8766"});
    MemberLog(f.store, stage, k_library).set_addresses({"192.168.1.40:8766"});
    // A server moved: it says where it is now.
    MemberLog(f.store, server, k_library).set_addresses({"sync.church.example.org:7433"});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find(laptop.machine)->addresses == std::vector<std::string>{"192.168.1.20:8766"});
    CHECK(m.find(hall.machine)->addresses == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    CHECK(m.find(server.machine)->addresses == std::vector<std::string>{"sync.church.example.org:7433"});
    CHECK(m.find("church")->addresses.empty());

    // The invite names each one that takes connections, the church not.
    const auto machines_in = [](const seventhslide::sync::SignedInvite& invite) {
        std::vector<std::string> out;
        for (const auto& c : invite.invite.through) {
            out.push_back(c.machine);
        }
        return out;
    };
    const auto invite = f.invited();
    auto named = std::vector<std::string>{hall.machine, laptop.machine, server.machine, stage.machine};
    std::ranges::sort(named);
    CHECK(machines_in(invite) == named);
    const seventhslide::sync::ComputerAddress at_laptop{laptop.machine, laptop.key.public_key(), {"192.168.1.20:8766"}};
    CHECK(std::ranges::count(invite.invite.through, at_laptop) == 1);

    // A viewer says so too: it is a computer always on, that keeps the library
    // for the others, as often as not.
    MemberLog(f.store, pew, k_library).set_addresses({"192.168.1.50:8766"});
    CHECK(f.members().find(pew.machine)->addresses == std::vector<std::string>{"192.168.1.50:8766"});
    CHECK(f.members().refused.empty());

    // Its role changing leaves them as they are.
    f.log.set_role(hall.machine, Role::Viewer, f.admin());
    CHECK(f.members().find(hall.machine)->addresses
          == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    f.log.set_role(hall.machine, Role::Editor, f.admin());
    CHECK(f.members().find(hall.machine)->addresses
          == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    MemberLog(f.store, hall, k_library).set_addresses({});
    MemberLog(f.store, pew, k_library).set_addresses({});

    // None, and it is named no more; nor once it is off the list.
    MemberLog(f.store, laptop, k_library).set_addresses({});
    MemberLog(f.store, stage, k_library).leave();
    const auto later = f.invited();
    CHECK(machines_in(later) == std::vector<std::string>{server.machine});
    CHECK_THROWS(MemberLog(f.store, stage, k_library).set_addresses({"192.168.1.40:8766"}));

    // Only the computer itself, and only addresses.
    CHECK_THROWS_AS(MemberLog(f.store, laptop, k_library).set_addresses({"no port"}), std::invalid_argument);
    CHECK_THROWS_AS(MemberLog(f.store, laptop, k_library)
                        .set_addresses(std::vector<std::string>(seventhslide::sync::k_most_addresses + 1,
                                                                "10.0.0.1:8766")),
                    std::invalid_argument);
    // Nor is anything written that would not read back.
    CHECK_THROWS_AS(f.log.invite(Role::Editor, k_expires, f.admin(), {},
                                 seventhslide::sync::ComputerAddress{"church", who("church").key.public_key(),
                                                                     {"10.0.0.5:0"}}),
                    std::invalid_argument);
    auto office = who("office");
    f.admit(office);
    const Identity forged{office.machine, office.machine, SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, office.machine), "addresses",
                json{{"addresses", {"203.0.113.9:8766"}}}, {});
    write_entry(f.store, laptop, 4, seen_in(f.store, laptop.machine), "addresses",
                json{{"addresses", {"not an address"}}}, {});
    const auto after = f.members();
    CHECK(after.find(office.machine)->addresses.empty());
    CHECK(refused_for(after, office.machine, "not that computer's"));
    CHECK(after.find(laptop.machine)->addresses.empty());
    CHECK(refused_for(after, laptop.machine, "an address is not one"));
}

TEST_CASE("An invite carries the library's name and the computer that made it", "[sync][members]")
{
    Founded f;
    const auto church_key = f.church.key.public_key();
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin(), "Grace Church",
                                   seventhslide::sync::ComputerAddress{"church", church_key, {"10.0.0.5:8766"}});
    const auto invite = read_invite(code).invite;
    CHECK(invite.name == "Grace Church");
    REQUIRE(invite.from.has_value());
    CHECK(invite.from->machine == "church");
    CHECK(invite.from->key == church_key);
    CHECK(invite.from->addresses == std::vector<std::string>{"10.0.0.5:8766"});
    CHECK_FALSE(f.invited(Role::Viewer).invite.from.has_value());
}

TEST_CASE("Roles change, and nothing about a removed computer counts after", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 3);

    f.log.set_role(laptop.machine, Role::Viewer, f.admin());
    auto m = f.members();
    CHECK(m.find(laptop.machine)->role == Role::Viewer);
    CHECK(m.find(laptop.machine)->files_kept == 3);
    CHECK(m.may_have_written(laptop.machine, 3));
    CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    CHECK_FALSE(m.may_write(laptop.machine));

    // Made an editor again, it keeps the count it had until it moves.
    f.log.set_role(laptop.machine, Role::Editor, f.admin());
    m = f.members();
    CHECK(m.find(laptop.machine)->role == Role::Editor);
    CHECK(m.find(laptop.machine)->to_move());
    CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 4);
    m = f.members();
    CHECK(m.may_have_written(laptop.machine, 4));
    CHECK_FALSE(m.may_have_written(laptop.machine, 5));
    laptop = moving(laptop);
    CHECK_FALSE(m.find(laptop.machine)->to_move());
    CHECK(m.may_have_written(laptop.machine, 4));

    f.wrote(laptop.machine, 5);
    f.log.remove(laptop.machine, f.admin());
    m = f.members();
    CHECK(m.find(laptop.machine)->removed);
    CHECK(m.find(laptop.machine)->files_kept == 5);
    CHECK(m.may_have_written(laptop.machine, 5));
    CHECK_FALSE(m.may_have_written(laptop.machine, 6));
    CHECK_FALSE(m.may_write(laptop.machine));

    // Nothing about it counts after.
    f.log.set_role(laptop.machine, Role::Editor, f.admin());
    m = f.members();
    CHECK(m.find(laptop.machine)->removed);
    REQUIRE(m.refused.size() == 1);
    CHECK_THAT(m.refused[0].why, ContainsSubstring("not a member"));

    SECTION("the size limit")
    {
        f.log.set_size_limit(50LL * 1024 * 1024 * 1024, f.admin());
        CHECK(f.members().size_limit == 50LL * 1024 * 1024 * 1024);
        CHECK_THROWS_AS(f.log.set_size_limit(-1, f.admin()), std::invalid_argument);
    }
    SECTION("a viewer with the admin key may be made an editor")
    {
        auto server = who("server");
        f.admit(server, Role::Viewer);
        f.log.set_key_holder(server.machine, true, f.admin());
        CHECK(f.members().find(server.machine)->role == Role::Viewer);
        CHECK_FALSE(f.members().may_have_written(server.machine, 1));
        f.log.set_role(server.machine, Role::Editor, f.admin());
        m = f.members();
        CHECK(m.find(server.machine)->role == Role::Editor);
        CHECK(m.may_have_written(server.machine, 1));
        // Made a viewer again, it holds no admin key until given one.
        f.log.set_role(server.machine, Role::Viewer, f.admin());
        CHECK_FALSE(f.members().find(server.machine)->holds_admin_key);
    }
    SECTION("a viewer given the admin key, by the admin key alone")
    {
        auto pew = who("pew");
        f.admit(pew, Role::Viewer);
        CHECK_FALSE(f.members().find(pew.machine)->holds_admin_key);
        f.log.set_key_holder(pew.machine, true, f.admin());
        CHECK(f.members().find(pew.machine)->holds_admin_key);
        // It writes none of the library all the same.
        CHECK_FALSE(f.members().may_write(pew.machine));
        CHECK_FALSE(f.members().may_have_written(pew.machine, 1));
        // It does admin work there, with the key; told to stop, it does no more.
        MemberLog(f.store, pew, k_library).set_size_limit(7, f.admin());
        CHECK(f.members().size_limit == 7);
        f.log.set_key_holder(pew.machine, false, f.admin());
        CHECK_FALSE(f.members().find(pew.machine)->holds_admin_key);
        MemberLog(f.store, pew, k_library).set_size_limit(9, f.admin());
        CHECK(f.members().size_limit == 7);
        CHECK(refused_for(f.members(), pew.machine, "may not"));
        f.log.set_key_holder(pew.machine, true, SigningKey::generate());
        CHECK_FALSE(f.members().find(pew.machine)->holds_admin_key);
        CHECK(refused_for(f.members(), "church", "admin key"));
    }
    SECTION("admin work without the admin key counts for nothing")
    {
        auto office = who("office");
        f.admit(office);
        f.log.set_role(office.machine, Role::Viewer, SigningKey::generate());
        m = f.members();
        CHECK(m.find(office.machine)->role == Role::Editor);
        REQUIRE(m.refused.size() == 2);
        CHECK_THAT(m.refused[1].why, ContainsSubstring("admin key"));
    }
    SECTION("a viewer may not do admin work, even with the key")
    {
        auto pew = who("pew");
        f.admit(pew, Role::Viewer);
        MemberLog(f.store, pew, k_library).set_size_limit(1, f.admin());
        m = f.members();
        CHECK(m.size_limit == 0);
        CHECK_THAT(m.refused.back().why, ContainsSubstring("may not"));
    }
}

TEST_CASE("Two computers apart: a removal wins over a role change", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto office = who("office");
    f.admit(laptop);
    f.admit(office);

    // The laptop has the same list, then the two work apart.
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);

    SECTION("neither having seen the other")
    {
        f.log.remove(office.machine, f.admin());
        on_laptop.set_role(office.machine, Role::Viewer, f.admin());
    }
    SECTION("the laptop had seen more")
    {
        f.log.remove(office.machine, f.admin());
        on_laptop.set_size_limit(1, f.admin());
        on_laptop.set_role(office.machine, Role::Viewer, f.admin());
    }
    SECTION("the church had seen more")
    {
        on_laptop.set_role(office.machine, Role::Viewer, f.admin());
        f.log.set_size_limit(1, f.admin());
        f.log.remove(office.machine, f.admin());
    }
    copy_entries(laptop_store, f.store);
    copy_entries(f.store, laptop_store);
    const auto at_church = f.members();
    const auto at_laptop = read_members(laptop_store, k_library);
    CHECK(at_church.find(office.machine)->removed);
    CHECK(at_laptop.find(office.machine)->removed);
    CHECK(at_church.members == at_laptop.members);
    CHECK(at_church.size_limit == at_laptop.size_limit);
}

TEST_CASE("Changing the password replaces the admin key, and the old one signs nothing after",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto old_admin = f.admin();

    const auto changed = f.log.replace_admin("roses of sharon", f.admin(), k_quick);
    CHECK(changed.recovery_code.empty());  // the code on paper stands
    auto m = f.members();
    CHECK(*m.admin == changed.admin.public_key());
    CHECK(*m.recovery == seventhslide::sync::key_from_recovery_code(f.founded.recovery_code)
                             ->public_key());
    CHECK(m.refused.empty());
    CHECK(f.store.admin_keys().size() == 2);
    CHECK(f.log.unlock_admin("roses of sharon") == changed.admin);
    CHECK_FALSE(f.log.unlock_admin(k_passphrase).has_value());

    // Someone who kept the old key gets nowhere.
    f.log.set_role(laptop.machine, Role::Viewer, old_admin);
    m = f.members();
    CHECK(m.find(laptop.machine)->role == Role::Editor);
    REQUIRE(m.refused.size() == 1);
    CHECK_THAT(m.refused[0].why, ContainsSubstring("admin key"));
    // An invite made with the old key admits nobody either.
    seventhslide::sync::Invite late{k_library, Role::Editor, k_expires, "0000000000000000", {}};
    late.founding = m.founding;
    auto too_late = who("late");
    join(f.store, too_late, read_invite(seventhslide::sync::invite_code(late, old_admin)));
    CHECK(f.members().find(too_late.machine) == nullptr);

    SECTION("the recovery code sets a new password, and nothing else")
    {
        const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        f.log.set_role(laptop.machine, Role::Viewer, recovery);
        CHECK(f.members().find(laptop.machine)->role == Role::Editor);

        const auto recovered = f.log.replace_admin("hyssop and myrrh", recovery, k_quick);
        CHECK_FALSE(recovered.recovery_code.empty());  // the code is spent: a new one
        m = f.members();
        CHECK(*m.admin == recovered.admin.public_key());
        CHECK(*m.recovery == seventhslide::sync::key_from_recovery_code(recovered.recovery_code)
                                 ->public_key());
        CHECK(f.log.unlock_admin("hyssop and myrrh") == recovered.admin);
        // The code is spent with the key it belonged to.
        f.log.replace_admin("cedars of lebanon", recovery, k_quick);
        CHECK(*f.members().admin == recovered.admin.public_key());
        CHECK(f.log.unlock_admin("hyssop and myrrh") == recovered.admin);
        CHECK_FALSE(f.log.unlock_admin("cedars of lebanon").has_value());
    }
    SECTION("a new recovery code with the password")
    {
        const auto code = f.log.replace_recovery(changed.admin);
        CHECK(code != f.founded.recovery_code);
        CHECK(*f.members().recovery
              == seventhslide::sync::key_from_recovery_code(code)->public_key());
    }
}

TEST_CASE("The gate lets in only what members may have written", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    auto stranger = who("stranger");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    const Gate gate(f.members());

    seventhslide::sync::ChangeFile file;
    file.library = k_library;
    file.machine = laptop.machine;
    file.sequence = 1;
    const auto by = [&](const Identity& id, const json& j) {
        return seal(j, {{k_signed_as_computer, &id.key}});
    };
    // ``c`` as ``id`` writes it: stamped by its key.
    const auto stamped = [](seventhslide::sync::ChangeFile c, const Identity& id) {
        c.stamp = seventhslide::sync::stamp_file(id.key, c.library, c.machine, c.sequence);
        return seventhslide::sync::change_file_to_json(c);
    };
    const auto body = stamped(file, laptop);

    CHECK(gate.change_file(laptop.machine, 1, by(laptop, body)).machine == laptop.machine);
    CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(stranger, body)),
                      ContainsSubstring("not that computer's"));
    CHECK_THROWS_WITH(gate.change_file(laptop.machine, 2, by(laptop, body)),
                      ContainsSubstring("not the file its name says"));
    file.machine = stranger.machine;
    CHECK_THROWS_AS(gate.change_file(stranger.machine, 1, by(stranger, stamped(file, stranger))),
                    seventhslide::sync::NotYet);
    file.machine = pew.machine;
    CHECK_THROWS_WITH(gate.change_file(pew.machine, 1, by(pew, stamped(file, pew))),
                      ContainsSubstring("may not change"));
    file.machine = laptop.machine;
    file.library = "ffffffffffffffffffffffffffffffff";
    CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(laptop, stamped(file, laptop))),
                      ContainsSubstring("another library"));
    file.library = k_library;

    SECTION("a change file without its writer's stamp")
    {
        // None, another file's, another computer's, another library's.
        auto unstamped = file;
        CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp = seventhslide::sync::stamp_file(laptop.key, k_library, laptop.machine, 2);
        CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp = seventhslide::sync::stamp_file(pew.key, k_library, laptop.machine, 1);
        CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp =
            seventhslide::sync::stamp_file(laptop.key, "ffffffffffffffffffffffffffffffff", laptop.machine, 1);
        CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        CHECK_NOTHROW(gate.change_file(laptop.machine, 1, by(laptop, stamped(file, laptop))));
    }

    SECTION("snapshots")
    {
        seventhslide::sync::SnapshotIndex snapshot;
        snapshot.library = k_library;
        snapshot.machine = laptop.machine;
        snapshot.files = {{"church", 2}};
        snapshot.stamps = {{"church", seventhslide::sync::stamp_file(f.church.key, k_library, "church", 2)}};
        CHECK(gate.snapshot({laptop.machine, 2}, by(laptop, snapshot_index_to_json(snapshot))).machine
              == laptop.machine);
        CHECK_THROWS_WITH(gate.snapshot({laptop.machine, 3}, by(laptop, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("not the snapshot its name says"));
        // Counting the files of a computer the list knows nothing of: not
        // yet, as its entries may be on their way.
        auto unknown = snapshot;
        unknown.files = {{"church", 2}, {"ghost", 1'000'000}};
        CHECK_THROWS_AS(gate.snapshot({laptop.machine, 1'000'002}, by(laptop, snapshot_index_to_json(unknown))),
                        seventhslide::sync::NotYet);
        // Each count is the word of the computer whose files it counts: not
        // past the file it stamped, nor stamped by another, nor unstamped.
        const auto refused = ContainsSubstring("did not stamp them");
        auto inflated = snapshot;
        inflated.files = {{"church", 1'000'000}};
        CHECK_THROWS_WITH(gate.snapshot({laptop.machine, 1'000'000}, by(laptop, snapshot_index_to_json(inflated))),
                          refused);
        auto borrowed = snapshot;
        borrowed.stamps = {{"church", seventhslide::sync::stamp_file(laptop.key, k_library, "church", 2)}};
        CHECK_THROWS_WITH(gate.snapshot({laptop.machine, 2}, by(laptop, snapshot_index_to_json(borrowed))), refused);
        auto unstamped = snapshot;
        unstamped.stamps.clear();
        CHECK_THROWS_WITH(gate.snapshot({laptop.machine, 2}, by(laptop, snapshot_index_to_json(unstamped))), refused);
        // Of its own files, whatever its writer stamps: as it may delete them.
        auto own = snapshot;
        own.files[laptop.machine] = 1'000'000;
        own.stamps[laptop.machine] = seventhslide::sync::stamp_file(laptop.key, k_library, laptop.machine, 1'000'000);
        CHECK_NOTHROW(gate.snapshot({laptop.machine, 1'000'002}, by(laptop, snapshot_index_to_json(own))));
        // Of a computer whose joining does not count, its invite withdrawn
        // meanwhile, by the key it joined with.
        auto turned = who("turned");
        const auto code = f.invited();
        seventhslide::test::TempDir elsewhere;
        FolderStore apart(elsewhere.path / "sync");
        copy_entries(f.store, apart);
        join(apart, turned, code);
        f.log.withdraw_invite(code.invite.id, f.admin());
        copy_entries(apart, f.store);
        // One whose invite no admin of the library made: nobody knows it.
        auto outsider = who("outsider");
        seventhslide::sync::Invite forged;
        forged.library = k_library;
        forged.expires = k_expires;
        forged.id = "0000000000000000";
        forged.founding = f.members().founding;
        join(f.store, outsider, read_invite(seventhslide::sync::invite_code(forged, SigningKey::generate())));
        const Gate later_gate(f.members());
        REQUIRE(later_gate.members().find(turned.machine) == nullptr);
        auto of_refused = snapshot;
        of_refused.files[turned.machine] = 3;
        of_refused.stamps[turned.machine] = seventhslide::sync::stamp_file(turned.key, k_library, turned.machine, 3);
        CHECK_NOTHROW(later_gate.snapshot({laptop.machine, 5}, by(laptop, snapshot_index_to_json(of_refused))));
        of_refused.stamps[turned.machine] = seventhslide::sync::stamp_file(laptop.key, k_library, turned.machine, 3);
        CHECK_THROWS_WITH(later_gate.snapshot({laptop.machine, 5}, by(laptop, snapshot_index_to_json(of_refused))),
                          refused);
        auto of_stranger = snapshot;
        of_stranger.files[outsider.machine] = 3;
        of_stranger.stamps[outsider.machine] =
            seventhslide::sync::stamp_file(outsider.key, k_library, outsider.machine, 3);
        CHECK_THROWS_WITH(later_gate.snapshot({laptop.machine, 5}, by(laptop, snapshot_index_to_json(of_stranger))),
                          ContainsSubstring("a computer this one does not know"));
        snapshot.machine = pew.machine;
        CHECK_THROWS_WITH(gate.snapshot({pew.machine, 2}, by(pew, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("may not write snapshots"));
        // One of an earlier format, with no parts, is not one.
        auto earlier = snapshot_index_to_json(snapshot);
        earlier["machine"] = laptop.machine;
        earlier["format"] = 2;
        CHECK_THROWS_WITH(gate.snapshot({laptop.machine, 2}, by(laptop, earlier)),
                          ContainsSubstring("not a snapshot in parts"));
        // One of a later format, by its label.
        auto later = earlier;
        later["format"] = seventhslide::sync::k_snapshot_format + 1;
        later.erase("records");
        CHECK(gate.snapshot({laptop.machine, 2}, by(laptop, later)).format
              == seventhslide::sync::k_snapshot_format + 1);
    }
    SECTION("snapshots' parts")
    {
        using seventhslide::sync::Gate;
        const std::string part = R"({"format":4,"records":[],"held":[],"media":[]})";
        const auto sha256 = seventhslide::crypto::sha256_hex(part);
        CHECK_NOTHROW(Gate::snapshot_part(sha256, part));
        CHECK_THROWS_WITH(Gate::snapshot_part(sha256, part + " "), ContainsSubstring("not the part its snapshot names"));
        const std::string broken = R"({"format":4,"records":[1],"held":[],"media":[]})";
        CHECK_THROWS_WITH(Gate::snapshot_part(seventhslide::crypto::sha256_hex(broken), broken),
                          ContainsSubstring("could not be read"));
        // A later format's, by its hash alone.
        const std::string later = R"({"format":5,"whatever":"comes"})";
        CHECK_NOTHROW(Gate::snapshot_part(seventhslide::crypto::sha256_hex(later), later));
    }
    SECTION("the key of a viewer with the admin key writes none of the library")
    {
        auto server = who("server");
        f.admit(server, Role::Viewer);
        f.log.set_key_holder(server.machine, true, f.admin());
        const Gate after(f.members());
        file.machine = server.machine;
        CHECK_THROWS_AS(after.change_file(server.machine, 1, by(server, stamped(file, server))),
                        seventhslide::sync::NotYet);
        seventhslide::sync::SnapshotIndex snapshot;
        snapshot.library = k_library;
        snapshot.machine = server.machine;
        snapshot.files = {{"church", 2}};
        snapshot.stamps = {{"church", seventhslide::sync::stamp_file(f.church.key, k_library, "church", 2)}};
        CHECK_THROWS_WITH(after.snapshot({server.machine, 2}, by(server, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("may not write snapshots"));
        // Its own entry still goes: where it is, what it is called.
        MemberLog(f.store, server, k_library).set_addresses({"sync.church.example.org:7433"});
        CHECK_NOTHROW(after.member_entry(server.machine, 2, f.store.read(Numbered::Members, server.machine, 2)));
    }
    SECTION("member list entries")
    {
        // The two joins pass; a founding entry does not, the library being
        // founded (the one it has is never offered again).
        CHECK_NOTHROW(gate.member_entry(laptop.machine, 1, f.store.read(Numbered::Members, laptop.machine, 1)));
        CHECK_NOTHROW(gate.member_entry(pew.machine, 1, f.store.read(Numbered::Members, pew.machine, 1)));
        CHECK_THROWS_WITH(gate.member_entry("church", 1, f.store.read(Numbered::Members, "church", 1)),
                          ContainsSubstring("founded already"));
        // A second founding, a join on a forged invite, a viewer's admin work.
        seventhslide::test::TempDir dir;
        FolderStore other(dir.path / "sync");
        MemberLog(other, who("usurper"), k_library).found(k_passphrase, k_quick);
        CHECK_THROWS_WITH(gate.member_entry("usurper", 1, other.read(Numbered::Members, "usurper", 1)),
                          ContainsSubstring("founded already"));
        // Genuine entries are let in, whether or not they count: that is the
        // list's to resolve, the same everywhere. A viewer's admin work.
        MemberLog(other, pew, k_library).set_size_limit(1, f.admin());
        CHECK_NOTHROW(gate.member_entry(pew.machine, 1, other.read(Numbered::Members, pew.machine, 1)));
        // Not genuine: under another name, signed by another, from nobody known.
        CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, other.read(Numbered::Members, pew.machine, 1)),
                          ContainsSubstring("not the entry its name says"));
        MemberLog(other, {pew.machine, pew.machine, SigningKey::generate()}, k_library).set_size_limit(2, f.admin());
        CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, other.read(Numbered::Members, pew.machine, 2)),
                          ContainsSubstring("not that computer's"));
        MemberLog(other, who("nobody"), k_library).set_size_limit(3, f.admin());
        CHECK_THROWS_AS(gate.member_entry("nobody", 1, other.read(Numbered::Members, "nobody", 1)),
                        seventhslide::sync::NotYet);
    }
    SECTION("locked admin keys")
    {
        const auto fingerprint = f.admin().public_key().fingerprint();
        const auto text = f.store.read_admin_key(fingerprint);
        CHECK_NOTHROW(gate.admin_key(fingerprint, text));
        CHECK_THROWS_WITH(gate.admin_key(std::string(64, '0'), text),
                          ContainsSubstring("not the key its name says"));
        const auto other = SigningKey::generate();
        CHECK_THROWS_WITH(gate.admin_key(other.public_key().fingerprint(),
                                         seventhslide::sync::seal_admin_key(
                                             seventhslide::sync::lock_admin_key(other, "x", k_quick), other)),
                          ContainsSubstring("not this library's admin key"));
        CHECK_THROWS_WITH(gate.admin_key(fingerprint, "{}"), ContainsSubstring("not one"));
        // A computer joining through several may be sent it before the list
        // that names it: it is asked for again once the list is here.
        CHECK_THROWS_AS(Gate(seventhslide::sync::Members{}).admin_key(fingerprint, text),
                        seventhslide::sync::NotYet);
    }
}

TEST_CASE("A computer joining lets in no founding but the one its invite names", "[sync][members]")
{
    Founded f;
    const auto invite = f.invited();
    // The founding entry as stored, by its digest.
    const auto founding = f.store.read(Numbered::Members, "church", 1);
    CHECK(invite.invite.founding == seventhslide::crypto::sha256_hex(founding));
    CHECK(f.members().founding == invite.invite.founding);

    seventhslide::test::TempDir dir;
    FolderStore laptop(dir.path / "laptop");
    auto joiner = who("laptop");
    join(laptop, joiner, invite);
    // A computer it joins through founds a library of its own under the
    // library's uid, under a machine id that comes before any other.
    FolderStore forged(dir.path / "forged");
    MemberLog(forged, {"-", "Usurper", SigningKey::generate()}, k_library).found(k_passphrase, k_quick);
    const auto gate = [&] { return Gate(read_members(laptop, k_library), nullptr, invite.invite.founding); };
    CHECK_THROWS_WITH(gate().member_entry("-", 1, forged.read(Numbered::Members, "-", 1)),
                      ContainsSubstring("not the founding this computer's invite names"));
    // Nor is any let in without an invite to name one: it waits for that.
    CHECK_THROWS_AS(Gate(read_members(laptop, k_library), nullptr, std::string()).member_entry("church", 1, founding),
                    seventhslide::sync::NotYet);
    // The church's entries come, each through the gate as the list stands.
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        for (const auto n : f.store.sequences(Numbered::Members, machine)) {
            const auto text = f.store.read(Numbered::Members, machine, n);
            REQUIRE_NOTHROW(gate().member_entry(machine, n, text));
            laptop.write(Numbered::Members, machine, n, text);
        }
    }
    const auto list = read_members(laptop, k_library);
    INFO(describe(list));
    REQUIRE(list.founded());
    CHECK(*list.admin == f.admin().public_key());
    REQUIRE(list.find("church") != nullptr);
    CHECK(list.find("church")->founded);
    CHECK(list.find("-") == nullptr);
    REQUIRE(list.find(joiner.machine) != nullptr);
    CHECK_FALSE(list.find(joiner.machine)->removed);
    CHECK_THROWS_WITH(gate().member_entry("-", 1, forged.read(Numbered::Members, "-", 1)),
                      ContainsSubstring("founded already"));
}

TEST_CASE("A member list entry is of a size an honest one is, and a computer joins by an invite the list's admin "
          "key signed",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const Gate gate(f.members());
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "other");

    // A viewer names itself, with its picture.
    const auto named = [&](const std::string& name, const std::string& image) {
        json body{{"format", seventhslide::sync::k_member_format},
                  {"library", k_library},
                  {"machine", pew.machine},
                  {"sequence", 2},
                  {"seen", seen_in(f.store, pew.machine)},
                  {"time", "2026-01-01T00:00:00Z"},
                  {"kind", "name"},
                  {"name", name}};
        if (!image.empty()) {
            body["picture"] = {{"image", image}};
        }
        return seal(body, {{k_signed_as_computer, &pew.key}});
    };
    CHECK_NOTHROW(gate.member_entry(pew.machine, 2, named("Pew", {})));
    CHECK_NOTHROW(
        gate.member_entry(pew.machine, 2, named("Pew", std::string(seventhslide::sync::k_largest_picture, 'A'))));
    const auto too_large = ContainsSubstring("larger than any is");
    CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, named(std::string(1024 * 1024, 'a'), {})), too_large);
    const std::string large_picture(seventhslide::sync::k_largest_name_entry, 'A');
    CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, named("Pew", large_picture)), too_large);
    const std::string long_name(seventhslide::sync::k_longest_computer_name + 1, 'a');
    CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, named(long_name, {})),
                      ContainsSubstring("no name a computer may go by"));
    // Any other entry has room for what an honest one says, and no more.
    write_entry(other, pew, 2, seen_in(f.store, pew.machine), "addresses",
                {{"addresses", json::array()}, {"pad", std::string(seventhslide::sync::k_largest_member_entry, 'a')}},
                {});
    CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, other.read(Numbered::Members, pew.machine, 2)), too_large);
    // Nor is one written here that no other computer would take.
    CHECK_THROWS(MemberLog(f.store, pew, k_library)
                     .rename("Pew", {{}, {}, std::string(seventhslide::sync::k_largest_name_entry, 'A')}));

    // Joining under a new machine id: by an invite the list's admin key
    // signed, that the entry proves it holds.
    auto good = who("good");
    join(other, good, f.invited());
    CHECK_NOTHROW(gate.member_entry(good.machine, 1, other.read(Numbered::Members, good.machine, 1)));
    // By one no admin key of the list's signed: not yet, as a password
    // changed may be on its way.
    seventhslide::sync::Invite forged;
    forged.library = k_library;
    forged.expires = k_expires;
    forged.id = "0000000000000000";
    forged.founding = f.members().founding;
    auto forger = who("forger");
    join(other, forger, read_invite(seventhslide::sync::invite_code(forged, SigningKey::generate())));
    CHECK_THROWS_AS(gate.member_entry(forger.machine, 1, other.read(Numbered::Members, forger.machine, 1)),
                    seventhslide::sync::NotYet);
    // Without proof of holding it, or an invite at all: refused.
    const auto real = f.invited();
    const auto cheat = joining(who("cheat"), real);
    const auto one_time = SigningKey::generate();
    const auto offered = [&](const Identity& by, const json& fields, const SigningKey& proof,
                             std::int64_t sequence = 1) {
        seventhslide::test::TempDir at;
        FolderStore entry(at.path / "sync");
        write_entry(entry, by, sequence, json::object(), "join", fields,
                    {{seventhslide::sync::k_signed_as_invite, &proof}});
        gate.member_entry(by.machine, sequence, entry.read(Numbered::Members, by.machine, sequence));
    };
    const auto fields = seventhslide::test::join_fields(cheat, real);
    CHECK_THROWS_WITH(offered(cheat, fields, one_time), ContainsSubstring("does not prove it holds an invite"));
    auto bad = fields;
    bad["invite"] = "none";
    CHECK_THROWS_WITH(offered(cheat, bad, *real.secret), ContainsSubstring("not an invite code"));
    // Nor under another machine id than the invite gives it, or by a later
    // entry than its first.
    const auto elsewhere = who("elsewhere");
    CHECK_THROWS_WITH(offered(elsewhere, seventhslide::test::join_fields(elsewhere, real), *real.secret),
                      ContainsSubstring("not the one its invite gives it"));
    CHECK_THROWS_WITH(offered(cheat, fields, *real.secret, 2), ContainsSubstring("its own first entry"));
    CHECK_NOTHROW(offered(cheat, fields, *real.secret));
    // Moving from a machine id that is not its computer's, or not known yet;
    // to one that does not follow it; from its own.
    const auto moves = [&](const Identity& by, const Identity& to) {
        seventhslide::test::TempDir at;
        FolderStore entry(at.path / "sync");
        write_entry(entry, to, 1, json::object(), "move",
                    {{"computer", {{"machine", to.machine}, {"key", to.key.public_key().base64()}}},
                     {"from", by.machine},
                     {"files_kept", 0}},
                    {});
        gate.member_entry(to.machine, 1, entry.read(Numbered::Members, to.machine, 1));
    };
    const Identity pews{pew.machine, "mover", SigningKey::generate()};
    CHECK_THROWS_WITH(moves(pews, moving(pews)), ContainsSubstring("not its own"));
    CHECK_THROWS_AS(moves(elsewhere, moving(elsewhere)), seventhslide::sync::NotYet);
    CHECK_THROWS_WITH(moves(pew, moving(moving(pew))), ContainsSubstring("not the one it moves to"));
    CHECK_NOTHROW(moves(pew, moving(pew)));
}

namespace {

/// A store of member list entries held in memory, each read counted: one
/// entries are written to by the thousand without a disk.
class EntryStore final : public seventhslide::sync::SyncStore {
public:
    int member_reads = 0;

    std::vector<std::string> machines(Numbered kind) override
    {
        std::vector<std::string> out;
        for (const auto& [name, text] : files_) {
            if (name.kind == kind && (out.empty() || out.back() != name.machine)) {
                out.push_back(name.machine);
            }
        }
        return out;
    }
    std::vector<std::int64_t> sequences(Numbered kind, std::string_view machine) override
    {
        std::vector<std::int64_t> out;
        for (const auto& [name, text] : files_) {
            if (name.kind == kind && name.machine == machine) {
                out.push_back(name.sequence);
            }
        }
        return out;
    }
    std::string read(Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        member_reads += kind == Numbered::Members ? 1 : 0;
        return files_.at({kind, std::string(machine), sequence});
    }
    void write(Numbered kind, std::string_view machine, std::int64_t sequence, std::string_view contents) override
    {
        files_.emplace(Name{kind, std::string(machine), sequence}, std::string(contents));
    }
    void set_aside(Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        files_.erase({kind, std::string(machine), sequence});
    }
    void set_aside_snapshot(const seventhslide::sync::SnapshotName&) override {}
    void drop_changes_through(std::string_view, std::int64_t) override {}
    std::int64_t dropped_through(std::string_view) override { return 0; }
    std::vector<seventhslide::sync::SnapshotName> snapshots() override { return {}; }
    std::string read_snapshot(const seventhslide::sync::SnapshotName&) override { throw std::runtime_error("none"); }
    void write_snapshot(const seventhslide::sync::SnapshotName&, std::string_view) override {}
    bool remove_snapshot(const seventhslide::sync::SnapshotName&) override { return true; }
    std::vector<seventhslide::sync::PartFile> parts() override { return {}; }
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
        Numbered kind;
        std::string machine;
        std::int64_t sequence = 0;
        friend auto operator<=>(const Name&, const Name&) = default;
    };
    std::map<Name, std::string> files_;
};

}  // namespace

TEST_CASE("A thousand turns of entries two computers wrote are placed as before, each entry read once",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    std::int64_t entries = 0;
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        for (const auto n : f.store.sequences(Numbered::Members, machine)) {
            store.write(Numbered::Members, machine, n, f.store.read(Numbered::Members, machine, n));
            ++entries;
        }
    }
    // Each renames itself having seen the other's last: every entry comes
    // after one of the other's, the deepest order there is.
    constexpr int k_turns = 1000;
    auto church_n = store.sequences(Numbered::Members, "church").back();
    std::int64_t laptop_n = 1;
    for (int i = 0; i < k_turns; ++i) {
        ++church_n;
        write_entry(store, f.church, church_n, {{laptop.machine, laptop_n}}, "name",
                    {{"name", "Church " + std::to_string(i)}}, {});
        ++laptop_n;
        write_entry(store, laptop, laptop_n, {{"church", church_n}}, "name",
                    {{"name", "Laptop " + std::to_string(i)}}, {});
        entries += 2;
    }
    const auto m = read_members(store, k_library);
    INFO(describe(m));
    CHECK(m.waiting.empty());
    CHECK(m.refused.empty());
    CHECK(m.find("church")->name == "Church " + std::to_string(k_turns - 1));
    CHECK(m.find(laptop.machine)->name == "Laptop " + std::to_string(k_turns - 1));
    CHECK(m.heads.at("church") == church_n);
    CHECK(m.heads.at(laptop.machine) == laptop_n);
    CHECK(store.member_reads == entries);
    // One more comes: only it is read, and the list resolved again from
    // what was read already.
    write_entry(store, laptop, laptop_n + 1, {{"church", church_n}}, "name", {{"name", "Laptop"}}, {});
    const auto again = read_members(store, k_library);
    CHECK(again.find(laptop.machine)->name == "Laptop");
    CHECK(again.heads.at(laptop.machine) == laptop_n + 1);
    CHECK(store.member_reads == entries + 1);
}

TEST_CASE("Thousands of moves, each having seen all before it, are placed in one read", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        for (const auto n : f.store.sequences(Numbered::Members, machine)) {
            store.write(Numbered::Members, machine, n, f.store.read(Numbered::Members, machine, n));
        }
    }
    constexpr unsigned k_moves = 5000;
    for (unsigned n = 0; n < k_moves; ++n) {
        write_move(store, laptop, {{laptop.machine, 1}});
        laptop = moving(laptop);
    }
    const auto m = read_members(store, k_library);
    CHECK(m.refused.empty());
    CHECK(m.waiting.empty());
    CHECK(m.members.size() == k_moves + 2);
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(laptop.machine)});
}

TEST_CASE("No file nested deeper than any is let in: an entry, a change file, a snapshot's part", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    const Gate gate(f.members());
    // As deep as forty kilobytes of brackets go (within what an entry may
    // be), signed as it is, in a field no version reads: what no JSON
    // library here would write.
    const std::string deep = std::string(20000, '[') + std::string(20000, ']');
    const auto padded = [&](const json& body) {
        auto text = body.dump();
        text.pop_back();
        return text + R"(,"pad":)" + deep + "}";
    };
    const auto sealed = [](const std::string& body, const SigningKey& key) {
        const json signature{{"as", k_signed_as_computer},
                             {"key", key.public_key().base64()},
                             {"signature", seventhslide::crypto::to_base64(key.sign(body))}};
        const json head{{"format", seventhslide::sync::k_envelope_format}, {"signatures", json::array({signature})}};
        return head.dump() + "\n" + body;
    };

    // A viewer may name itself; not so.
    const json name{{"format", seventhslide::sync::k_member_format},
                    {"library", k_library},
                    {"machine", pew.machine},
                    {"sequence", 2},
                    {"seen", seen_in(f.store, "")},
                    {"time", "2026-01-01T00:00:00Z"},
                    {"kind", "name"},
                    {"name", "Pew"}};
    CHECK_NOTHROW(gate.member_entry(pew.machine, 2, sealed(name.dump(), pew.key)));
    CHECK_THROWS_WITH(gate.member_entry(pew.machine, 2, sealed(padded(name), pew.key)),
                      ContainsSubstring("nested too deep"));

    seventhslide::sync::ChangeFile file;
    file.library = k_library;
    file.machine = laptop.machine;
    file.sequence = 1;
    file.stamp = seventhslide::sync::stamp_file(laptop.key, k_library, laptop.machine, 1);
    const auto change = seventhslide::sync::change_file_to_json(file);
    CHECK(gate.change_file(laptop.machine, 1, sealed(change.dump(), laptop.key)).machine == laptop.machine);
    CHECK_THROWS_WITH(gate.change_file(laptop.machine, 1, sealed(padded(change), laptop.key)),
                      ContainsSubstring("nested too deep"));

    const auto part = padded(json{{"format", 4}, {"records", json::array()}, {"held", json::array()}, {"media", json::array()}});
    CHECK_THROWS_WITH(Gate::snapshot_part(seventhslide::crypto::sha256_hex(part), part),
                      ContainsSubstring("nested too deep"));
}

TEST_CASE("A signage machine joins holding nothing, and is one for good", "[sync][members][signage]")
{
    Founded f;
    auto laptop = who("laptop");
    auto sign = who("sign");
    f.admit(laptop);
    f.admit(sign, Role::Signage);
    MemberLog own(f.store, sign, k_library);

    // Joined: no change file of its own counts, and no admin key.
    const auto first = f.members();
    const auto* joined = first.find(sign.machine);
    REQUIRE(joined != nullptr);
    INFO(describe(first));
    CHECK(joined->role == Role::Signage);
    CHECK(joined->files_kept == 0);
    CHECK_FALSE(joined->has_edited);
    CHECK_FALSE(joined->has_admin_key());
    CHECK_FALSE(f.members().holds_library(sign.machine));
    CHECK_FALSE(f.members().may_write(sign.machine));
    CHECK(f.members().holds_library(laptop.machine));

    // It names itself, and says where it takes connections, as any member;
    // an invite never names it as a way in, holding nothing to let one in to.
    own.rename("Lobby screen");
    own.set_addresses({"10.0.0.9:7433"});
    MemberLog(f.store, laptop, k_library).set_addresses({"10.0.0.8:7433"});
    CHECK(f.members().find(sign.machine)->name == "Lobby screen");
    const auto through = f.invited().invite.through;
    CHECK(std::ranges::none_of(through, [&](const auto& c) { return c.machine == sign.machine; }));
    CHECK(std::ranges::any_of(through, [&](const auto& c) { return c.machine == laptop.machine; }));

    // No role change to or from a signage machine: refused here, and on the
    // list when written all the same.
    CHECK_THROWS_AS(f.log.set_role(sign.machine, Role::Editor, f.admin()), std::invalid_argument);
    CHECK_THROWS_AS(f.log.set_role(laptop.machine, Role::Signage, f.admin()), std::invalid_argument);
    CHECK_THROWS_AS(f.log.set_key_holder(sign.machine, true, f.admin()), std::invalid_argument);
    const auto by_hand = [&](const std::string& kind, json fields) {
        const auto next = static_cast<std::int64_t>(f.store.sequences(Numbered::Members, "church").size()) + 1;
        write_entry(f.store, f.church, next, seen_in(f.store, "church"), kind, std::move(fields),
                    {{k_signed_as_admin, &f.admin()}});
    };
    by_hand("role", {{"target", sign.machine}, {"role", "editor"}});
    by_hand("role", {{"target", laptop.machine}, {"role", "signage"}, {"held", json::object()}});
    by_hand("holds_key", {{"target", sign.machine}, {"holds", true}});
    const auto after = f.members();
    INFO(describe(after));
    CHECK(after.find(sign.machine)->role == Role::Signage);
    CHECK(after.find(laptop.machine)->role == Role::Editor);
    CHECK_FALSE(after.find(sign.machine)->has_admin_key());
    CHECK(refused_for(after, "church", "a signage machine is one for good"));
    CHECK(refused_for(after, "church", "holds no admin key"));

    // Nor does it do admin work, whatever signs the entry.
    own.set_size_limit(1000, f.admin());
    const auto limited = f.members();
    CHECK(limited.size_limit == 0);
    CHECK(refused_for(limited, sign.machine, "may not"));
}

TEST_CASE("The gate refuses a signage machine's files, whoever built on them", "[sync][members][signage]")
{
    Founded f;
    auto laptop = who("laptop");
    auto sign = who("sign");
    f.admit(laptop);
    f.admit(sign, Role::Signage);
    const auto by = [&](const Identity& id, const json& j) { return seal(j, {{k_signed_as_computer, &id.key}}); };

    // The laptop's change file says it was made on top of the machine's: no
    // matter, the machine's is never one.
    seventhslide::sync::ChangeFile laptops;
    laptops.library = k_library;
    laptops.machine = laptop.machine;
    laptops.sequence = 1;
    laptops.seen = {{sign.machine, 1}};
    f.store.write(Numbered::Changes, laptop.machine, 1, by(laptop, change_file_to_json(laptops)));
    seventhslide::sync::Vouches vouches(f.store);
    vouches.refresh();
    REQUIRE(vouches.up_to(sign.machine, f.members()) == 1);
    const Gate gate(f.members(), &vouches);
    CHECK_FALSE(gate.may_count(sign.machine, 1));

    seventhslide::sync::ChangeFile signs;
    signs.library = k_library;
    signs.machine = sign.machine;
    signs.sequence = 1;
    CHECK_THROWS_WITH(gate.change_file(sign.machine, 1, by(sign, change_file_to_json(signs))),
                      ContainsSubstring("signage machine"));

    seventhslide::sync::SnapshotIndex snapshot;
    snapshot.library = k_library;
    snapshot.machine = sign.machine;
    snapshot.files = {{"church", 2}};
    CHECK_THROWS_WITH(gate.snapshot({sign.machine, 2}, by(sign, snapshot_index_to_json(snapshot))),
                      ContainsSubstring("may not write snapshots"));
    // Its own entries go, as any member's.
    CHECK_NOTHROW(gate.member_entry(sign.machine, 1, f.store.read(Numbered::Members, sign.machine, 1)));
}

TEST_CASE("The gate takes a change file from the member that wrote it", "[sync][members][file]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    auto sign = who("sign");
    auto stranger = who("stranger");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    f.admit(sign, Role::Signage);
    const Gate gate(f.members());
    const seventhslide::sync::FileId first{laptop.machine, 1};
    const auto written = [](const seventhslide::sync::FileId& id, const Identity& by,
                            const std::string& library = k_library) {
        seventhslide::sync::FileChanges file;
        file.file = id;
        file.last = id.sequence;
        file.counter = 1;
        file.records[{"songs", std::string(32, 'a')}].fields["title"].value = "Joy";
        return seventhslide::sync::write_change_file({library, by.computer, "2026-12-25T10:00:00Z"}, file, by.key);
    };
    const auto text = written(first, laptop);
    CHECK(gate.changes(first, text).changes->records.size() == 1);

    // Not as its writer made it: another's word, however well signed.
    CHECK_THROWS_AS(gate.changes(first, written(first, stranger)), seventhslide::sync::DamagedFile);
    CHECK_THROWS_AS(gate.changes(first, written(first, f.church)), seventhslide::sync::DamagedFile);
    const auto name = seventhslide::sync::change_file_name(k_library, first);
    CHECK_THROWS_AS(gate.changes(first, seventhslide::sync::sign_file(name, "{}", stranger.key)),
                    seventhslide::sync::DamagedFile);
    CHECK_THROWS_AS(gate.changes({laptop.machine, 2}, text), seventhslide::sync::DamagedFile);
    CHECK_THROWS_AS(gate.changes(first, written(first, laptop, std::string(32, 'f'))),
                    seventhslide::sync::DamagedFile);
    // As its writer made it, and no file of a library.
    CHECK_THROWS_AS(gate.changes(first, seventhslide::sync::sign_file(name, "{}", laptop.key)),
                    seventhslide::sync::RefusedFile);

    CHECK_THROWS_AS(gate.changes({stranger.machine, 1}, written({stranger.machine, 1}, stranger)),
                    seventhslide::sync::NotYet);
    CHECK_THROWS_WITH(gate.changes({sign.machine, 1}, written({sign.machine, 1}, sign)),
                      ContainsSubstring("signage machine"));
    // Whether a viewer's counts is asked apart.
    CHECK_NOTHROW(gate.changes({pew.machine, 1}, written({pew.machine, 1}, pew)));
    CHECK_THROWS_AS(gate.admit_change_file(pew.machine, 1), seventhslide::sync::NotYet);
}

TEST_CASE("The gate takes a snapshot of what each computer signed, and says whether it may be joined now",
          "[sync][members][snapshot]")
{
    namespace sync = seventhslide::sync;
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    auto stranger = who("stranger");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    // Of ``by``'s, holding the first files of each of ``writers``, as they
    // stamped them.
    const auto written = [](const Identity& by, const std::vector<const Identity*>& writers) {
        sync::SnapshotLabel label;
        label.schema = seventhslide::db::k_schema_version;
        label.origin = {k_library, by.computer, "2026-12-25T10:00:00Z"};
        label.machine = by.machine;
        label.counter = 1;
        for (const auto* writer : writers) {
            const auto name = sync::change_file_name(k_library, {writer->machine, 2});
            const auto text = sync::sign_file(name, "{}", writer->key);
            label.files[writer->machine] = {2, sync::read_signed(name, text).stamp, {}};
        }
        return std::pair(label, sync::write_snapshot_index(label, by.key));
    };
    const Gate gate(f.members());
    const auto [label, text] = written(laptop, {&laptop, &f.church});
    CHECK(gate.snapshot_label(label.name(), text) == label);
    CHECK(gate.may_join(label));

    // Not its writer's.
    CHECK_THROWS_AS(gate.snapshot_label({"church", label.name().files}, text), sync::DamagedFile);
    // By one who writes none, or is not known.
    const auto [pews, pews_text] = written(pew, {&laptop});
    CHECK_THROWS_WITH(gate.snapshot_label(pews.name(), pews_text), ContainsSubstring("may not write snapshots"));
    CHECK_FALSE(gate.may_join(pews));
    const auto [strangers, strangers_text] = written(stranger, {&laptop});
    CHECK_THROWS_AS(gate.snapshot_label(strangers.name(), strangers_text), sync::NotYet);
    // With files of one not known, or that their computer did not stamp.
    const auto [unknown, unknown_text] = written(laptop, {&stranger});
    CHECK_THROWS_AS(gate.snapshot_label(unknown.name(), unknown_text), sync::NotYet);
    auto forged = label;
    forged.files.at("church").count = 3;
    CHECK_THROWS_WITH(gate.snapshot_label(forged.name(), sync::write_snapshot_index(forged, laptop.key)),
                      ContainsSubstring("did not stamp"));

    // With files that do not count it is let in, and joined by no one.
    const auto [with_pews, with_pews_text] = written(laptop, {&laptop, &pew});
    CHECK(gate.snapshot_label(with_pews.name(), with_pews_text) == with_pews);
    CHECK_FALSE(gate.may_join(with_pews));
    // Nor is one whose writer writes no more.
    f.log.set_role(laptop.machine, Role::Viewer, f.admin());
    CHECK_FALSE(Gate(f.members()).may_join(label));
}

TEST_CASE("An entry naming a role this SeventhSlide does not know is refused alone", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    // An earlier SeventhSlide, met with a later role: the role change and the
    // invite naming it are refused, and the entries after them count.
    for (const auto& [kind, fields] :
         {std::pair<std::string, json>{"role", {{"target", laptop.machine}, {"role", "projectionist"}}},
          std::pair<std::string, json>{"invite", {{"invite", "0123456789abcdef"}, {"role", "projectionist"},
                                                  {"expires", k_expires}}}}) {
        const auto next = static_cast<std::int64_t>(f.store.sequences(Numbered::Members, "church").size()) + 1;
        write_entry(f.store, f.church, next, seen_in(f.store, "church"), kind, fields,
                    {{k_signed_as_admin, &f.admin()}});
    }
    f.log.set_size_limit(5000, f.admin());
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.size() == 2);
    CHECK(refused_for(list, "church", "not a role"));
    CHECK(list.find(laptop.machine)->role == Role::Editor);
    CHECK(list.size_limit == 5000);
    CHECK(list.invites.empty());
}

TEST_CASE("A signed envelope is read back as it was, or refused", "[sync][members]")
{
    const auto key = SigningKey::generate();
    const auto admin = SigningKey::generate();
    const json body{{"kind", "test"}, {"n", 3}, {"list", {1, 2}}};
    const auto text = seal(body, {{k_signed_as_computer, &key}, {k_signed_as_admin, &admin}});
    const auto back = unseal(text, "A test");
    CHECK(back.body == body);
    REQUIRE(back.signatures.size() == 2);
    CHECK(*back.signed_as(k_signed_as_computer) == key.public_key());
    CHECK(*back.signed_as(k_signed_as_admin) == admin.public_key());
    CHECK(back.signed_as("recovery") == nullptr);

    // A line of who signed it, then the body's bytes, which the signatures
    // cover as they are: the same document written another way is not
    // what was signed.
    const auto line = text.find('\n');
    REQUIRE(line != std::string::npos);
    const auto head = text.substr(0, line);
    CHECK(text.substr(line + 1) == body.dump());
    CHECK_THROWS_WITH(unseal(head + "\n" + body.dump(2), "A test"), ContainsSubstring("not its key's"));
    auto changed = body;
    changed["n"] = 4;
    CHECK_THROWS_WITH(unseal(head + "\n" + changed.dump(), "A test"), ContainsSubstring("not its key's"));
    auto unsigned_head = json::parse(head);
    unsigned_head["signatures"] = json::array();
    CHECK_THROWS_WITH(unseal(unsigned_head.dump() + "\n" + body.dump(), "A test"),
                      ContainsSubstring("not signed"));
    auto newer = json::parse(head);
    newer["format"] = 99;
    CHECK_THROWS_WITH(unseal(newer.dump() + "\n" + body.dump(), "A test"), ContainsSubstring("newer version"));
    // Each line is its JSON and no more.
    CHECK_THROWS_WITH(unseal(head + '\0' + "more\n" + body.dump(), "A test"),
                      ContainsSubstring("not a signed document"));
    // A head with no body after it, or of a format below this one's, is none.
    CHECK_THROWS_WITH(unseal(head, "A test"), ContainsSubstring("not a signed document"));
    auto lower = json::parse(head);
    lower["format"] = 1;
    CHECK_THROWS_WITH(unseal(lower.dump() + "\n" + body.dump(), "A test"),
                      ContainsSubstring("not a signed document"));
    CHECK_THROWS_WITH(unseal("[]", "A test"), ContainsSubstring("A test could not be read"));
    CHECK_THROWS_WITH(unseal(body.dump(), "A test"), ContainsSubstring("no format"));
}

TEST_CASE("An entry made with an old admin key does not count, however early it claims to be",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto office = who("office");
    f.admit(laptop);
    f.admit(office);
    const auto old_admin = f.admin();

    f.log.replace_admin("roses of sharon", f.admin(), k_quick);
    const auto new_admin_key = *f.members().admin;

    // The laptop, holding the old key, writes as if it had not seen the
    // change: it claims to have seen only the founding and the office's join.
    write_entry(f.store, laptop, 2, {{"church", 1}, {office.machine, 1}}, "role",
                {{"target", office.machine}, {"role", "viewer"}, {"held", json::object()}},
                {{k_signed_as_admin, &old_admin}});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(*m.admin == new_admin_key);
    CHECK(m.find(office.machine)->role == Role::Editor);
    CHECK(refused_for(m, laptop.machine, "admin key replaced meanwhile"));
}

TEST_CASE("A removed computer's entries made apart from its removal do not count",
          "[sync][members]")
{
    Founded f;
    // Its id comes before "church": where two password changes tie, its would
    // win.
    auto abel = who("abel");
    join(f.store, abel, one_with(f.invited(), f.admin(), [&](const auto& invite) {
             return joining(abel, invite).machine < f.church.machine;
         }));
    const auto old_admin = f.admin();
    const auto apart = seen_in(f.store, abel.machine);

    // The church removes abel, then changes the password.
    f.log.remove(abel.machine, f.admin());
    const auto changed = f.log.replace_admin("roses of sharon", f.admin(), k_quick);

    // Abel, apart, holding the old password, tries to take the library: a
    // password change of its own, and a size limit.
    const auto stolen = SigningKey::generate();
    write_entry(f.store, abel, 2, apart, "admin", {{"admin", stolen.public_key().base64()}},
                {{k_signed_as_admin, &old_admin}});
    write_entry(f.store, abel, 3, apart, "limit", {{"bytes", 1}},
                {{k_signed_as_admin, &old_admin}});

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(abel.machine)->removed);
    CHECK(*m.admin == changed.admin.public_key());
    CHECK(m.size_limit == 0);
    CHECK(refused_for(m, abel.machine, "removal"));
    CHECK(f.log.unlock_admin("roses of sharon") == changed.admin);
}

TEST_CASE("The recovery code wins over a password change made apart from it", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const bool laptop_first = GENERATE(false, true);
    join(f.store, laptop, one_with(f.invited(), f.admin(), [&](const auto& invite) {
             return (joining(laptop, invite).machine < f.church.machine) == laptop_first;
         }));
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);

    // The laptop changes the password; the church, apart, recovers with the
    // code.
    MemberLog(laptop_store, laptop, k_library).replace_admin("thorns and thistles", f.admin(), k_quick);
    const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    const auto recovered = f.log.replace_admin("roses of sharon", recovery, k_quick);
    copy_entries(laptop_store, f.store);
    copy_entries(f.store, laptop_store);

    for (auto* store : {&f.store, &laptop_store}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(*m.admin == recovered.admin.public_key());
        // Placed first, the laptop's counts, and the code's replaces it.
        CHECK(refused_for(m, laptop.machine, "admin key replaced meanwhile") != laptop_first);
        CHECK(m.refused.empty() == laptop_first);
    }
}

TEST_CASE("What an invite leaves on the list gets nobody else in", "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    auto laptop = who("laptop");
    join(f.store, laptop, read_invite(code));
    const auto invite_on_the_list = [&] {
        return unseal(f.store.read(Numbered::Members, laptop.machine, 1), "entry").body.at("invite").get<std::string>();
    };
    // A computer that has seen nothing since the invite was made, as a viewer
    // with the list could pretend to be.
    const auto first_entries = [&](const Identity&) {
        return json{{"church", read_invite(code).invite.seen.at("church")}};
    };

    SECTION("the secret is not on the list")
    {
        CHECK(f.store.read(Numbered::Members, laptop.machine, 1)
                  .find(seventhslide::crypto::to_base64(read_invite(code).secret->seed()))
              == std::string::npos);
        CHECK_FALSE(read_invite(invite_on_the_list()).secret.has_value());
        // MemberLog will not write a join without it.
        auto thief = who("thief");
        CHECK_THROWS_WITH(join(f.store, thief, read_invite(invite_on_the_list())),
                          ContainsSubstring("Ask for a new one"));
    }
    SECTION("a join on it, unproved, is refused")
    {
        const auto thief = joining(who("thief"), read_invite(code));
        write_entry(f.store, thief, 1, first_entries(thief), "join",
                    {{"computer", {{"machine", thief.machine}, {"key", thief.key.public_key().base64()}}},
                     {"invite", invite_on_the_list()}},
                    {});
        const auto m = f.members();
        CHECK(m.find(thief.machine) == nullptr);
        CHECK(refused_for(m, thief.machine, "does not prove"));
    }
    SECTION("a proof by another key is no proof")
    {
        const auto thief = joining(who("thief"), read_invite(code));
        const auto other = SigningKey::generate();
        write_entry(f.store, thief, 1, first_entries(thief), "join",
                    {{"computer", {{"machine", thief.machine}, {"key", thief.key.public_key().base64()}}},
                     {"invite", invite_on_the_list()}},
                    {{seventhslide::sync::k_signed_as_invite, &other}});
        CHECK(f.members().find(thief.machine) == nullptr);
        CHECK(refused_for(f.members(), thief.machine, "does not prove"));
    }
    SECTION("the laptop's entry proves the invite for the laptop only")
    {
        const auto entry = f.store.read(Numbered::Members, laptop.machine, 1);
        const auto laptop_key = *unseal(entry, "entry").signed_as(k_signed_as_computer);
        CHECK(seventhslide::sync::proved_invite(entry, k_library, laptop_key).has_value());
        CHECK_FALSE(seventhslide::sync::proved_invite(entry, k_library, pew.key.public_key()).has_value());
        CHECK_FALSE(seventhslide::sync::proved_invite(entry, "ffffffffffffffffffffffffffffffff", laptop_key).has_value());
        CHECK_FALSE(seventhslide::sync::proved_invite("not an entry", k_library, laptop_key).has_value());
    }
}

TEST_CASE("A join on an invite without a proof is refused", "[sync][members]")
{
    Founded f;
    seventhslide::sync::Invite bare;
    bare.library = k_library;
    bare.role = Role::Editor;
    bare.expires = k_expires;
    bare.id = "0123456701234567";
    bare.seen = {{"church", 1}};
    auto body = bare.to_json();
    body.erase("proof");
    const auto sealed = seal(body, {{k_signed_as_admin, &f.admin()}});
    CHECK_THROWS_WITH(read_invite(sealed), ContainsSubstring("no proof"));

    auto laptop = who("laptop");
    const auto one_time = SigningKey::generate();
    write_entry(f.store, laptop, 1, {{"church", 1}}, "join",
                {{"computer", {{"machine", laptop.machine}, {"key", laptop.key.public_key().base64()}}},
                 {"invite", sealed}},
                {{seventhslide::sync::k_signed_as_invite, &one_time}});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(laptop.machine) == nullptr);
    CHECK(refused_for(m, laptop.machine, "no proof"));
    // Still, it joined rather than founded the library.
    const auto read = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(read.now() != nullptr);
    CHECK(seventhslide::sync::joined_here(*read.now(), laptop.machine));
    CHECK_FALSE(seventhslide::sync::joined_here(*read.now(), "church"));
    const auto other = seventhslide::sync::member_list(f.store, "ffffffffffffffffffffffffffffffff");
    REQUIRE(other.now() != nullptr);
    CHECK_FALSE(seventhslide::sync::joined_here(*other.now(), laptop.machine));
    CHECK_FALSE(seventhslide::sync::proved_invite(f.store.read(Numbered::Members, laptop.machine, 1), k_library,
                                                  laptop.key.public_key())
                    .has_value());
}

TEST_CASE("The list says which invites were used, and who has been an editor", "[sync][members]")
{
    Founded f;
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    const auto unused = f.invited();
    auto laptop = who("laptop");
    auto pew = who("pew");
    join(f.store, laptop, read_invite(code));
    f.admit(pew, Role::Viewer);
    auto m = f.members();
    CHECK(m.invites_used.contains(read_invite(code).invite.id));
    CHECK_FALSE(m.invites_used.contains(unused.invite.id));

    CHECK(m.find("church")->has_edited);
    CHECK(m.find(laptop.machine)->has_edited);
    CHECK_FALSE(m.find(pew.machine)->has_edited);
    // A viewer made so keeps having been one; one made an editor has now.
    f.log.set_role(laptop.machine, Role::Viewer, f.admin());
    CHECK(f.members().find(laptop.machine)->has_edited);
    f.log.set_role(pew.machine, Role::Editor, f.admin());
    f.log.set_role(pew.machine, Role::Viewer, f.admin());
    CHECK(f.members().find(pew.machine)->has_edited);
}

TEST_CASE("The list says each invite made, until it is used or withdrawn", "[sync][members]")
{
    Founded f;
    const auto viewer = f.invited(Role::Viewer);
    const auto editor = f.invited();
    const auto expired = read_invite(f.log.invite(Role::Editor, k_expired, f.admin()));
    auto m = f.members();
    INFO(describe(m));
    REQUIRE(m.invites.size() == 3);
    CHECK(m.invites.at(viewer.invite.id)
          == seventhslide::sync::InviteMade{viewer.invite.id, Role::Viewer, k_expires, "church"});
    // The invite did not see what says it was made: a join waits for nothing
    // the computer that made it has not passed on.
    CHECK(viewer.invite.seen.at("church") == 1);
    // One run out is on the list still, but not waiting.
    const auto waiting = seventhslide::sync::waiting_invites(m);
    REQUIRE(waiting.size() == 2);
    CHECK(std::ranges::none_of(waiting, [&](const auto& w) { return w.id == expired.invite.id; }));

    auto pew = who("pew");
    join(f.store, pew, viewer);
    m = f.members();
    CHECK_FALSE(m.invites.contains(viewer.invite.id));
    CHECK(m.invites.contains(editor.invite.id));

    f.log.withdraw_invite(editor.invite.id, f.admin());
    m = f.members();
    CHECK_FALSE(m.invites.contains(editor.invite.id));
    CHECK(m.invites_withdrawn.contains(editor.invite.id));

    // A withdrawn invite admits nobody.
    auto late = who("late");
    join(f.store, late, editor);
    m = f.members();
    CHECK(m.find(late.machine) == nullptr);
    CHECK(refused_for(m, late.machine, "withdrawn"));
    CHECK(m.find(pew.machine) != nullptr);
}

TEST_CASE("A new admin key ends the invites made before it", "[sync][members]")
{
    Founded f;
    const auto before = f.invited(Role::Viewer);
    REQUIRE(f.members().invites.contains(before.invite.id));

    SECTION("a new password")
    {
        const auto changed = f.log.replace_admin("roses of sharon", f.admin(), k_quick);
        const auto after = read_invite(f.log.invite(Role::Editor, k_expires, changed.admin));
        const auto m = f.members();
        INFO(describe(m));
        // Not waiting: it admits nobody now. The one made since is.
        CHECK_FALSE(m.invites.contains(before.invite.id));
        CHECK(m.invites.contains(after.invite.id));
        auto late = who("late");
        join(f.store, late, before);
        CHECK(f.members().find(late.machine) == nullptr);
    }
    SECTION("the recovery code")
    {
        const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        (void)f.log.replace_admin("hyssop and myrrh", recovery, k_quick);
        CHECK(f.members().invites.empty());
    }
}

TEST_CASE("A withdrawal cancels a join by its invite that it had not seen", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = f.invited();
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);
    auto pew = who("pew");

    SECTION("a join made apart from the withdrawal does not count")
    {
        // The pew joins at the church, which makes it a viewer; the laptop,
        // apart, withdraws the invite.
        join(f.store, pew, code);
        f.log.set_role(pew.machine, Role::Viewer, f.admin());
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        copy_entries(f.store, laptop_store);
        const auto at_church = f.members();
        const auto at_laptop = read_members(laptop_store, k_library);
        INFO(describe(at_church));
        for (const auto* m : {&at_church, &at_laptop}) {
            CHECK(m->find(pew.machine) == nullptr);
            CHECK(refused_for(*m, pew.machine, "its invite was withdrawn"));
            CHECK(refused_for(*m, "church", "not a member"));
            CHECK(m->invites_withdrawn.contains(code.invite.id));
        }
        CHECK(at_church.members == at_laptop.members);
    }
    SECTION("a join the withdrawal had seen stands")
    {
        join(f.store, pew, code);
        copy_entries(f.store, laptop_store);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine) != nullptr);
        CHECK(m.refused.empty());
    }
    SECTION("a withdrawal made with a password changed meanwhile does not count")
    {
        join(f.store, pew, code);
        f.log.replace_admin("roses of sharon", f.admin(), k_quick);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine) != nullptr);
        CHECK(refused_for(m, laptop.machine, "admin key replaced meanwhile"));
        CHECK_FALSE(m.invites_withdrawn.contains(code.invite.id));
    }
}

TEST_CASE("Two computers agree on the list once each has the other's entries, those of a computer whose join does "
          "not count too",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto stage = who("stage");
    f.admit(laptop);
    f.admit(stage);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);
    auto server = who("server");
    bool removed = false;
    bool let_in = false;
    std::string behind;

    // Apart: a computer joins at the laptop, which goes on from there, and the
    // church ends what let it in.
    SECTION("its invite withdrawn, once it had said where it takes connections")
    {
        join(laptop_store, server, code);
        MemberLog(laptop_store, server, k_library).set_addresses({"192.168.1.20:8766"});
        on_laptop.remove(stage.machine, f.admin());
        f.log.withdraw_invite(code.invite.id, f.admin());
        removed = true;
    }
    SECTION("the password changed")
    {
        join(laptop_store, server, code);
        MemberLog(laptop_store, server, k_library).set_addresses({"192.168.1.20:8766"});
        f.log.replace_admin("roses of sharon", f.admin(), k_quick);
    }
    SECTION("its invite withdrawn, once it had moved to another machine id")
    {
        join(laptop_store, server, code);
        const auto moved = moving(server);
        MemberLog(laptop_store, moved, k_library).move(server.machine, 0);
        MemberLog(laptop_store, moved, k_library).set_addresses({"192.168.1.20:8766"});
        on_laptop.remove(stage.machine, f.admin());
        f.log.withdraw_invite(code.invite.id, f.admin());
        removed = true;
    }
    SECTION("its invite made under a new password that another by the recovery code cancels")
    {
        const auto changed = on_laptop.replace_admin("roses of sharon", f.admin(), k_quick);
        join(laptop_store, server, read_invite(on_laptop.invite(Role::Editor, k_expires, changed.admin)));
        MemberLog(laptop_store, server, k_library).set_addresses({"192.168.1.20:8766"});
        const auto recovery = seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        REQUIRE(recovery.has_value());
        f.log.replace_admin("hyssop and myrrh", *recovery, k_quick);
    }
    SECTION("moved on, and joined again by an invite that had not seen it move")
    {
        join(f.store, server, code);
        copy_entries(f.store, laptop_store);
        let_in = true;
        // The move is placed after the join.
        rename_often(laptop_store, server);
        const auto moved = moving(server);
        behind = moved.machine;
        MemberLog(laptop_store, moved, k_library).move(server.machine, 0);
        MemberLog(laptop_store, moved, k_library).set_addresses({"192.168.1.20:8766"});
        auto again = server;
        join(f.store, again, f.invited());
    }
    on_laptop.rename("Ada's laptop");

    take_entries(laptop_store, f.store);
    take_entries(f.store, laptop_store);
    const auto at_church = f.members();
    const auto at_laptop = read_members(laptop_store, k_library);
    INFO(describe(at_church));
    CHECK((at_church.find(server.machine) != nullptr) == let_in);
    CHECK((!let_in || at_church.find(server.machine)->removed));
    CHECK((behind.empty() || refused_for(at_church, behind, "off the list")));
    CHECK(at_church.find(laptop.machine)->name == "Ada's laptop");
    CHECK(at_church.find(stage.machine)->removed == removed);
    CHECK(at_church.waiting.empty());
    CHECK(at_church.members == at_laptop.members);
    CHECK(at_church.refused.size() == at_laptop.refused.size());
    REQUIRE(f.store.machines(Numbered::Members) == laptop_store.machines(Numbered::Members));
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        CHECK(f.store.sequences(Numbered::Members, machine) == laptop_store.sequences(Numbered::Members, machine));
    }
}

TEST_CASE("A computer whose join does not count has the key of its first entry, whatever another writes under its "
          "machine id",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    const auto second = f.log.invite(Role::Editor, k_expires, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    copy_entries(f.store, elsewhere);
    auto server = who("server");
    join(elsewhere, server, code);
    f.log.withdraw_invite(code.invite.id, f.admin());
    copy_entries(elsewhere, f.store);

    // Another computer joins by an invite of its own as number 2 of the
    // server's.
    const Identity stranger{server.machine, "Stranger", SigningKey::generate()};
    const auto invite = read_invite(second);
    REQUIRE(invite.secret.has_value());
    const json computer{{"machine", server.machine}, {"key", stranger.key.public_key().base64()}, {"name", "Stranger"}};
    write_entry(f.store, stranger, 2, json{{"church", 1}}, "join",
                json{{"computer", computer}, {"invite", invite.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    const auto theirs = f.store.read(Numbered::Members, server.machine, 2);
    CHECK_THROWS_WITH(Gate(read_members(elsewhere, k_library)).member_entry(server.machine, 2, theirs),
                      ContainsSubstring("by its own first entry alone"));

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(server.machine) == nullptr);
    REQUIRE(m.key_of(server.machine) != nullptr);
    CHECK(*m.key_of(server.machine) == server.key.public_key());
    // So the server's own next entry is taken, and no other's.
    write_entry(elsewhere, server, 3, json::object(), "name", json{{"name", "Server"}}, {});
    const auto own = elsewhere.read(Numbered::Members, server.machine, 3);
    CHECK_NOTHROW(Gate(m).member_entry(server.machine, 3, own));
    write_entry(f.store, stranger, 3, json::object(), "name", json{{"name", "Mine"}}, {});
    const auto not_own = f.store.read(Numbered::Members, server.machine, 3);
    CHECK_THROWS_WITH(Gate(m).member_entry(server.machine, 3, not_own), ContainsSubstring("not that computer's"));
}

TEST_CASE("Only a computer holding the admin key says an invite was made or withdrawn",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto code = f.invited();
    const auto next = static_cast<std::int64_t>(f.store.sequences(Numbered::Members, pew.machine).size()) + 1;
    // Signed by the pew alone: no admin key.
    write_entry(f.store, pew, next, seen_in(f.store, pew.machine), "withdraw", {{"invite", code.invite.id}}, {});
    write_entry(f.store, pew, next + 1, seen_in(f.store, pew.machine), "invite",
                {{"invite", "feedfacefeedface"}, {"role", "editor"}, {"expires", k_expires}}, {});
    const auto m = f.members();
    CHECK(m.invites.contains(code.invite.id));
    CHECK_FALSE(m.invites.contains("feedfacefeedface"));
    CHECK(m.invites_withdrawn.empty());
    CHECK(refused_for(m, pew.machine, "may not"));
}

TEST_CASE("An invite admits one computer, or two that used it apart", "[sync][members]")
{
    Founded f;
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    auto first = who("first");
    auto second = who("second");
    join(f.store, first, read_invite(code));

    SECTION("used again by a computer that had seen it used")
    {
        join(f.store, second, read_invite(code));
        const auto m = f.members();
        CHECK(m.find(first.machine) != nullptr);
        CHECK(m.find(second.machine) == nullptr);
        CHECK(refused_for(m, second.machine, "used already"));
    }
    SECTION("another by its id, with a one-time key of its own: it is another invite")
    {
        const auto again = read_invite(seventhslide::sync::invite_code(read_invite(code).invite, f.admin()));
        REQUIRE(again.invite.id == read_invite(code).invite.id);
        join(f.store, second, again);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(first.machine) != nullptr);
        CHECK(m.find(second.machine) != nullptr);
    }
    SECTION("used by two computers apart: both are in, for the password to remove one")
    {
        seventhslide::test::TempDir dir;
        FolderStore apart(dir.path / "sync");
        for (const auto n : f.store.sequences(Numbered::Members, "church")) {
            apart.write(Numbered::Members, "church", n, f.store.read(Numbered::Members, "church", n));
        }
        join(apart, second, read_invite(code));
        copy_entries(apart, f.store);
        const auto m = f.members();
        CHECK(m.find(first.machine) != nullptr);
        CHECK(m.find(second.machine) != nullptr);
        CHECK(m.refused.empty());
    }
}

TEST_CASE("A copy of a used invite code joins beside its first computer, until a password change made apart from "
          "it cancels it",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const auto invite = f.invited();
    join(f.store, laptop, invite);
    // Whoever kept a copy of the laptop's code writes a join, saying it saw
    // only what the invite saw.
    auto copy = who("copy");
    const auto join_by_copy = [&] { join_by_hand(f.store, copy, invite); };
    SECTION("made apart from the first use: on the list beside it, for an admin to remove")
    {
        join_by_copy();
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(laptop.machine) != nullptr);
        CHECK(m.find(copy.machine) != nullptr);
        check_everywhere(f.store);
    }
    SECTION("made apart from a password change: cancelled; the join the change saw stands")
    {
        const auto changed = f.log.replace_admin("cedars of lebanon", f.admin(), k_quick);
        join_by_copy();
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(copy.machine) == nullptr);
        CHECK(refused_for(m, copy.machine, "admin key replaced meanwhile"));
        REQUIRE(m.find(laptop.machine) != nullptr);
        CHECK_FALSE(m.find(laptop.machine)->removed);
        CHECK(*m.admin == changed.admin.public_key());
        check_everywhere(f.store);
    }
}

TEST_CASE("Joins written in numbers on an invite whose use they saw let no one in, and make no later entry larger",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const auto invite = f.invited();
    join(f.store, laptop, invite);
    REQUIRE(f.members().find(laptop.machine) != nullptr);
    // The laptop's code, kept: many joins by it, each a computer of its own,
    // each having seen the laptop's.
    const auto seen = seen_in(f.store, "");
    for (unsigned n = 0; n < 400; ++n) {
        auto junk = who("junk");
        join_by_hand(f.store, junk, invite, seen);
        CHECK_NOTHROW(
            Gate(f.members()).member_entry(junk.machine, 1, f.store.read(Numbered::Members, junk.machine, 1)));
    }
    const auto m = f.members();
    INFO(describe(m).substr(0, 2000));
    CHECK(m.members.size() == 2);
    CHECK(m.find(laptop.machine) != nullptr);
    CHECK(m.refused.size() == 400);
    CHECK(m.heads.size() == 2);
    // No computer ever had them on its list: they are nobody.
    CHECK(m.never_on.empty());
    // The admin's work goes on: its entries name the two computers alone.
    f.log.remove(laptop.machine, f.admin());
    CHECK(f.store.read(Numbered::Members, "church", f.store.sequences(Numbered::Members, "church").back()).size()
          < 2048);
    CHECK(f.members().find(laptop.machine)->removed);
}

TEST_CASE("A computer joining again under a new machine id leaves the one it was on the list under",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 3);
    MemberLog(f.store, laptop, k_library).rename("Laptop");
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());

    // Its library deleted, it joins again with none of it here.
    seventhslide::test::TempDir dir;
    FolderStore fresh(dir.path / "sync");
    auto again = laptop;
    join(fresh, again, read_invite(code));
    CHECK(fresh.sequences(Numbered::Members, again.machine) == std::vector<std::int64_t>{1});
    copy_entries(fresh, f.store);
    copy_entries(f.store, fresh);
    for (auto* store : {&f.store, &fresh}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.waiting.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.find(laptop.machine)->name == "Laptop");
        // What it wrote there counts as it did.
        CHECK(m.may_have_written(laptop.machine, 3));
        CHECK_FALSE(m.may_write(laptop.machine));
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
        CHECK(m.may_write(again.machine));
        CHECK(m.invites_used.contains(read_invite(code).invite.id));
    }
    // What it writes now goes under the new id, and counts everywhere.
    MemberLog(fresh, again, k_library).rename("Laptop again");
    copy_entries(fresh, f.store);
    CHECK(f.members().find(again.machine)->name == "Laptop again");
    check_everywhere(f.store);
}

TEST_CASE("What a computer wrote under the id it left counts, but what it wrote there after joining again",
          "[sync][members]")
{
    const auto check = [](bool join_first) {
        Founded f;
        auto laptop = who("laptop");
        f.admit(laptop);
        const auto apart = seen_in(f.store, laptop.machine);
        const auto code = one_with(f.invited(), f.admin(), [&](const auto& invite) {
            return (joining(laptop, invite).machine < laptop.machine) == join_first;
        });
        seventhslide::test::TempDir dir;
        FolderStore fresh(dir.path / "sync");
        auto again = laptop;
        join(fresh, again, code);
        // Written before it joined again, and not seen by the invite: by its
        // writer's lights, it was on the list.
        write_entry(f.store, laptop, 2, apart, "name", {{"name", "Before"}}, {});
        copy_entries(fresh, f.store);
        auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.find(laptop.machine)->name == "Before");
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
        // Written having seen its join again: refused.
        write_entry(f.store, laptop, 3, seen_in(f.store, laptop.machine), "name", {{"name", "After"}}, {});
        m = f.members();
        CHECK(m.find(laptop.machine)->name == "Before");
        CHECK(refused_for(m, laptop.machine, "had been removed"));
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check(true);
    }
    SECTION("the entry placed first")
    {
        check(false);
    }
}

TEST_CASE("A computer that left joins again by any new invite, under a new machine id", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 3);
    const auto made_before = f.log.invite(Role::Viewer, k_expires, f.admin());
    MemberLog(f.store, laptop, k_library).leave();
    REQUIRE(f.members().find(laptop.machine)->removed);

    auto again = laptop;
    join(f.store, again, read_invite(made_before));
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find(laptop.machine)->removed);
    CHECK(m.find(laptop.machine)->files_kept == 3);
    REQUIRE(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
    CHECK(m.find(again.machine)->role == Role::Viewer);
    check_everywhere(f.store);
}

TEST_CASE("A computer removed joins again by any invite it holds, under a new machine id", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto apart = seen_in(f.store, laptop.machine);
    const auto made_before = f.log.invite(Role::Editor, k_expires, f.admin());
    f.log.remove(laptop.machine, f.admin());
    REQUIRE(f.members().find(laptop.machine)->removed);
    const auto& key = laptop.key.public_key();

    SECTION("an invite made before its removal, as any other: withdrawing it keeps it out")
    {
        auto again = laptop;
        join(f.store, again, read_invite(made_before));
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.on_list(key) == std::vector{m.find(again.machine)});
        check_everywhere(f.store);
    }
    SECTION("what it wrote apart from its removal does not count")
    {
        write_entry(f.store, laptop, 2, apart, "name", {{"name", "Written apart"}}, {});
        const auto m = f.members();
        CHECK(m.find(laptop.machine)->name == "laptop");
        CHECK(refused_for(m, laptop.machine, "apart from its computer's removal"));
    }
    SECTION("not under its old machine id, by an entry after its first")
    {
        const auto invite = f.invited();
        write_entry(f.store, laptop, 2, seen_in(f.store, laptop.machine), "join",
                    seventhslide::test::join_fields(laptop, invite),
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
        const auto m = f.members();
        CHECK(m.find(laptop.machine)->removed);
        CHECK(refused_for(m, laptop.machine, "its own first entry"));
        check_everywhere(f.store);
    }
}

TEST_CASE("The code a computer joined by brings nobody back once it is removed or made a viewer", "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    CAPTURE(removed);
    Founded f;
    auto laptop = who("laptop");
    const auto code = f.invited();
    join(f.store, laptop, code);
    f.wrote(laptop.machine, 3);
    auto second = who("second");
    const auto end = [&](const std::string& id) {
        if (removed) {
            f.log.remove(id, f.admin());
        } else {
            f.log.set_role(id, Role::Viewer, f.admin());
        }
    };

    SECTION("used again apart from that, before it or after")
    {
        end(laptop.machine);
        join_by_hand(f.store, second, code);
        CHECK(refused_for(f.members(), second.machine, "its invite was withdrawn"));
    }
    SECTION("used again having seen it")
    {
        end(laptop.machine);
        join_by_hand(f.store, second, code, seen_in(f.store, ""));
        CHECK(refused_for(f.members(), second.machine, "used already"));
    }
    SECTION("used again once it moved to another machine id")
    {
        const auto moved = moving(laptop);
        MemberLog(f.store, moved, k_library).move(laptop.machine, 3);
        end(moved.machine);
        join_by_hand(f.store, second, code);
        CHECK(refused_for(f.members(), second.machine, "its invite was withdrawn"));
    }
    SECTION("used again once it joined by a later one")
    {
        const auto later = f.invited();
        auto again = laptop;
        join(f.store, again, later);
        end(again.machine);
        join_by_hand(f.store, second, GENERATE(true, false) ? code : later);
        CHECK(refused_for(f.members(), second.machine, "its invite was withdrawn"));
    }
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(second.machine) == nullptr);
    CHECK(m.refused.size() == 1);
    // What the admin did stands, and so does what the computer had written.
    const auto on = m.on_list(laptop.key.public_key());
    CHECK(on.size() == (removed ? 0 : 1));
    CHECK(std::ranges::all_of(on, [](const auto* member) { return member->role == Role::Viewer; }));
    CHECK(m.may_have_written(laptop.machine, 3));
    CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    CHECK(m.invites.empty());
    check_everywhere(f.store);
}

TEST_CASE("Only the codes of the computer removed or made a viewer are withdrawn", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const auto waiting = f.invited();
    const auto pew_code = f.invited();
    auto pew = who("pew");
    join(f.store, pew, pew_code);
    f.admit(laptop, Role::Viewer);

    SECTION("not one waiting, nor another computer's")
    {
        f.log.remove(laptop.machine, f.admin());
        const auto m = f.members();
        CHECK(m.invites_withdrawn.size() == 1);
        CHECK_FALSE(m.invites_withdrawn.contains(waiting.invite.id));
        CHECK_FALSE(m.invites_withdrawn.contains(pew_code.invite.id));
        CHECK(m.invites.contains(waiting.invite.id));
    }
    SECTION("none for one made an editor")
    {
        f.log.set_role(laptop.machine, Role::Editor, f.admin());
        CHECK(f.members().invites_withdrawn.empty());
    }
    SECTION("none for the first computer")
    {
        f.log.set_role("church", Role::Viewer, f.admin());
        CHECK(f.members().invites_withdrawn.empty());
        CHECK(f.members().find("church")->role == Role::Viewer);
    }
    SECTION("none without the list's own admin key")
    {
        f.log.remove(laptop.machine, SigningKey::generate());
        const auto m = f.members();
        CHECK(m.invites_withdrawn.empty());
        CHECK(m.refused.size() == 1);
        CHECK_FALSE(m.find(laptop.machine)->removed);
        return;
    }
    CHECK(f.members().refused.empty());
    check_everywhere(f.store);
}

TEST_CASE("A code whose withdrawal is cancelled is withdrawn all the same by an admin who removes its computer",
          "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto choir = who("choir");
    auto laptop = who("laptop");
    f.admit(office);
    f.admit(choir);
    const auto code = f.invited();
    join(f.store, laptop, code);
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / choir.machine);
    copy_entries(f.store, apart);

    MemberLog(f.store, office, k_library).set_role(laptop.machine, Role::Viewer, f.admin());
    f.log.set_role(laptop.machine, Role::Editor, f.admin());
    f.log.remove(laptop.machine, f.admin());
    MemberLog(apart, choir, k_library).remove(office.machine, f.admin());
    copy_entries(apart, f.store);
    auto copy = who("copy");
    join_by_hand(f.store, copy, code);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.on_list(laptop.key.public_key()).empty());
    CHECK(refused_for(m, copy.machine, "its invite was withdrawn"));
    check_everywhere(f.store);
}

TEST_CASE("A computer whose removal could not be written after its code was withdrawn is on the list, to remove again",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    FaultStore failing(f.dir.path / "sync");
    MemberLog log(failing, f.church, k_library);
    const auto end = [&] {
        if (removed) {
            log.remove(laptop.machine, f.admin());
        } else {
            log.set_role(laptop.machine, Role::Viewer, f.admin());
        }
    };
    {
        const auto full = failing.plan().scoped(
            {.ops = {StoreOp::Write}, .under = "members/church/", .skip = 1, .fault = Fault::WriteFails});
        CHECK_THROWS(end());
    }
    auto m = f.members();
    CHECK(m.find(laptop.machine)->role == Role::Editor);
    CHECK_FALSE(m.find(laptop.machine)->removed);
    CHECK(m.invites_withdrawn.size() == 1);
    end();
    m = f.members();
    CHECK(m.refused.empty());
    CHECK(m.find(laptop.machine)->removed == removed);
    CHECK((removed || m.find(laptop.machine)->role == Role::Viewer));
}

TEST_CASE("Whoever is on the list by the code of a computer removed or made a viewer stays, its files counting",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    CAPTURE(removed);
    Founded f;
    auto laptop = who("laptop");
    const auto code = f.invited();
    join(f.store, laptop, code);
    f.wrote(laptop.machine, 2);
    auto admin = f.admin();
    auto other = who("other");
    join_by_hand(f.store, other, code);
    std::string gone = laptop.machine;
    std::string stays = other.machine;

    SECTION("a computer given the same code")
    {
    }
    SECTION("the first by it, when the one with a copy of the code goes")
    {
        std::swap(gone, stays);
    }
    SECTION("one that has changed the password")
    {
        admin = MemberLog(f.store, other, k_library).replace_admin("roses of sharon", admin, k_quick).admin;
    }
    f.wrote(stays, 3);
    if (removed) {
        f.log.remove(gone, admin);
    } else {
        f.log.set_role(gone, Role::Viewer, admin);
    }
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.admin == admin.public_key());
    REQUIRE(m.find(stays) != nullptr);
    CHECK_FALSE(m.find(stays)->removed);
    CHECK(m.find(stays)->role == Role::Editor);
    CHECK(m.may_have_written(stays, 1000));
    CHECK(m.find(gone)->removed == removed);
    CHECK_FALSE(m.may_have_written(gone, 1000));
    CHECK(m.invites_withdrawn.contains(code.invite.id));
    check_everywhere(f.store);
}

TEST_CASE("A computer joining again by an invite that had not seen it join stays on the list under both ids, the "
          "same everywhere",
          "[sync][members]")
{
    // The office makes the invite, not having the laptop's join yet.
    Founded f;
    auto office = who("office");
    f.admit(office);
    seventhslide::test::TempDir dir;
    FolderStore at_office(dir.path / office.machine);
    copy_entries(f.store, at_office);
    auto laptop = who("laptop");
    f.admit(laptop);
    // Of two joins of one second, that of the lower id is the earlier.
    const auto made = MemberLog(at_office, office, k_library).invite(Role::Editor, k_expires, f.admin());
    const auto code = one_with(read_invite(made),
                               f.admin(), [&](const auto& invite) {
                                   return laptop.machine < joining(laptop, invite).machine;
                               });
    REQUIRE_FALSE(code.invite.seen.contains(laptop.machine));

    FolderStore fresh(dir.path / laptop.machine);
    auto again = laptop;
    join(fresh, again, code);
    for (auto* from : {&fresh, &at_office}) {
        copy_entries(*from, f.store);
    }
    for (auto* to : {&fresh, &at_office}) {
        copy_entries(f.store, *to);
    }
    for (auto* store : {&f.store, &at_office, &fresh}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(laptop.machine), m.find(again.machine)});
        CHECK(m.earlier_entry(*m.find(laptop.machine)));
        CHECK_FALSE(m.earlier_entry(*m.find(again.machine)));
    }
    check_everywhere(f.store);
}

TEST_CASE("A computer joins again by a new invite, the library deleted there or stopped", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.log.set_role(laptop.machine, Role::Viewer, f.admin());
    f.log.set_role(laptop.machine, Role::Editor, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore fresh(dir.path / "sync");
    if (GENERATE(true, false)) {
        MemberLog(f.store, laptop, k_library).leave();
    }
    auto again = laptop;
    join(fresh, again, f.invited());
    copy_entries(fresh, f.store);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find(laptop.machine)->removed);
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
    CHECK(m.find(again.machine)->role == Role::Editor);
    check_everywhere(f.store);
}

TEST_CASE("A machine id a computer leaves by joining again keeps the change files its invite's maker had",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 3);
    auto again = laptop;

    SECTION("as an editor, then as a viewer: neither id it left counts more")
    {
        f.admit(again);
        const auto second = again.machine;
        f.wrote(second, 2);
        f.admit(again, Role::Viewer);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.may_have_written(laptop.machine, 3));
        CHECK_FALSE(m.may_have_written(laptop.machine, 4));
        CHECK_FALSE(m.may_have_written(laptop.machine, 10));
        CHECK(m.may_have_written(second, 2));
        CHECK_FALSE(m.may_have_written(second, 3));
        CHECK_FALSE(m.may_have_written(again.machine, 1));
    }
    SECTION("as a viewer: the editor's files it had up to then still count")
    {
        f.admit(again, Role::Viewer);
        const auto m = f.members();
        CHECK(m.may_have_written(laptop.machine, 3));
        CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    }
    check_everywhere(f.store);
}

TEST_CASE("Removing or demoting one of a computer's ids leaves its other one's files as they were",
          "[sync][members]")
{
    // The laptop on the list twice: an earlier entry, and a later join by
    // an invite that had not seen it.
    Founded f;
    auto laptop = who("laptop");
    const auto made_first = f.log.invite(Role::Editor, k_expires, f.admin());
    f.admit(laptop);
    auto again = laptop;
    join(f.store, again, read_invite(made_first));
    REQUIRE(f.members().on_list(laptop.key.public_key()).size() == 2);
    f.wrote(laptop.machine, 2);
    f.wrote(again.machine, 2);

    f.log.remove(laptop.machine, f.admin());
    f.wrote(again.machine, 4);
    auto m = f.members();
    CHECK(m.may_have_written(laptop.machine, 2));
    CHECK_FALSE(m.may_have_written(laptop.machine, 3));
    CHECK(m.may_have_written(again.machine, 4));
    f.log.set_role(again.machine, Role::Viewer, f.admin());
    m = f.members();
    CHECK(m.may_have_written(again.machine, 4));
    CHECK_FALSE(m.may_have_written(again.machine, 5));
    check_everywhere(f.store);
}

TEST_CASE("An admin's change to an id its computer left by joining again, made apart, counts as placed before the "
          "join, whichever is",
          "[sync][members]")
{
    // The office, not having heard of the laptop joining again, makes its
    // old id a viewer and removes it, having two of its files where the
    // invite's maker had three.
    const auto check = [](bool join_first) {
        Founded f;
        auto office = who("office");
        auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        f.wrote(laptop.machine, 3);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / office.machine);
        copy_entries(f.store, at_office);
        for (std::int64_t n = 1; n <= 2; ++n) {
            at_office.write(Numbered::Changes, laptop.machine, n, "{}");
        }
        if (join_first) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, f.church);
        }
        const auto code = f.invited();
        FolderStore fresh(dir.path / laptop.machine);
        auto again = laptop;
        join(fresh, again, code);
        MemberLog(at_office, office, k_library).set_role(laptop.machine, Role::Viewer, f.admin());
        MemberLog(at_office, office, k_library).set_key_holder(laptop.machine, true, f.admin());
        MemberLog(at_office, office, k_library).remove(laptop.machine, f.admin());
        copy_entries(fresh, f.store);
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.may_have_written(laptop.machine, 2));
        CHECK_FALSE(m.may_have_written(laptop.machine, 3));
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check(true);
    }
    SECTION("the office's entries placed first")
    {
        check(false);
    }
}

TEST_CASE("A leave made apart from a join again keeps no more files than the join's invite, whichever is placed first",
          "[sync][members]")
{
    // The laptop, deleted there, joins again by an invite made when the
    // church had three of its files; its leave, written with five where it
    // was, had not reached the church.
    const auto check = [](bool join_first) {
        Founded f;
        auto laptop = who("laptop");
        f.admit(laptop);
        f.wrote(laptop.machine, 3);
        seventhslide::test::TempDir dir;
        FolderStore at_laptop(dir.path / laptop.machine);
        copy_entries(f.store, at_laptop);
        for (std::int64_t n = 1; n <= 5; ++n) {
            at_laptop.write(Numbered::Changes, laptop.machine, n, "{}");
        }
        const auto code = one_with(f.invited(), f.admin(), [&](const auto& invite) {
            return (joining(laptop, invite).machine < laptop.machine) == join_first;
        });
        MemberLog(at_laptop, laptop, k_library).leave();
        FolderStore fresh(dir.path / "again");
        auto again = laptop;
        join(fresh, again, code);
        copy_entries(at_laptop, f.store);
        copy_entries(fresh, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.may_have_written(laptop.machine, 3));
        CHECK_FALSE(m.may_have_written(laptop.machine, 4));
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check(true);
    }
    SECTION("the leave placed first")
    {
        check(false);
    }
}

TEST_CASE("A member list entry or an invite of an earlier SeventhSlide is refused: the library is to be synced anew",
          "[sync][members]")
{
    Founded f;
    auto body = unseal(f.store.read(Numbered::Members, "church", 1), "A member list entry").body;
    body["format"] = seventhslide::sync::k_member_format - 1;
    seventhslide::test::TempDir dir;
    FolderStore earlier(dir.path / "sync");
    earlier.write(Numbered::Members, "church", 1,
                  seal(body, {{k_signed_as_computer, &f.church.key}, {k_signed_as_admin, &f.admin()}}));
    const auto m = read_members(earlier, k_library);
    CHECK_FALSE(m.founded());
    CHECK(m.members.empty());
    CHECK(refused_for(m, "church", "synced anew"));
    // An invite says how many files its maker had.
    auto invite = f.invited().invite.to_json();
    invite.erase("files");
    CHECK_THROWS_WITH(read_invite(seal(invite, {{k_signed_as_admin, &f.admin()}})),
                      ContainsSubstring("no files"));
}

TEST_CASE("An entry that saw one not here waits for it", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "sync");
    copy_entries(f.store, other);
    f.admit(laptop);
    f.log.set_size_limit(10, f.admin());  // seen: laptop's join

    // A store with the church's entries but not the laptop's join.
    for (const auto n : f.store.sequences(Numbered::Members, "church")) {
        if (other.sequences(Numbered::Members, "church").size() < static_cast<std::size_t>(n)) {
            other.write(Numbered::Members, "church", n, f.store.read(Numbered::Members, "church", n));
        }
    }
    auto m = read_members(other, k_library);
    CHECK(m.size_limit == 0);
    REQUIRE(m.waiting.size() == 1);
    CHECK(m.waiting[0].machine == "church");
    // A new entry builds only on what is placed, never on one that waits:
    // the church's first and the one saying the invite was made.
    CHECK(m.heads.at("church") == 2);

    copy_entries(f.store, other);
    m = read_members(other, k_library);
    CHECK(m.size_limit == 10);
    CHECK(m.waiting.empty());
    CHECK(m.find(laptop.machine) != nullptr);
}

TEST_CASE("A hostile entry is refused, and the list goes on", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    auto stranger = who("stranger");

    SECTION("a name that is not text")
    {
        const auto invite = f.invited();
        write_entry(f.store, stranger, 1, seen_in(f.store, stranger.machine), "join",
                    {{"computer",
                      {{"machine", stranger.machine}, {"key", stranger.key.public_key().base64()}, {"name", 5}}},
                     {"invite", invite.sealed}},
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
        const auto m = f.members();
        CHECK(m.find(stranger.machine) == nullptr);
        CHECK(refused_for(m, stranger.machine, "name is not text"));
    }
    SECTION("a computer made a viewer without what the admin's computer had")
    {
        const auto next = f.store.sequences(Numbered::Members, "church").back() + 1;
        write_entry(f.store, f.church, next, seen_in(f.store, "church"), "role",
                    {{"target", laptop.machine}, {"role", "viewer"}}, {{k_signed_as_admin, &f.admin()}});
        CHECK(f.members().refused.size() == 1);
        CHECK(f.members().find(laptop.machine)->role == Role::Editor);
    }
    SECTION("a machine id that would leave the folder")
    {
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        const Identity escaping{"x", "x", stranger.key};
        write_entry(f.store, escaping, 1, seen_in(f.store, "x"), "join",
                    {{"computer", {{"machine", "../../escape"}, {"key", stranger.key.public_key().base64()}}},
                     {"invite", read_invite(code).sealed}},
                    {});
        CHECK(f.members().find("../../escape") == nullptr);
        CHECK_THROWS_AS(f.store.write(Numbered::Members, "../../escape", 1, "{}"),
                        std::invalid_argument);
        CHECK_THROWS_AS(f.store.sequences(Numbered::Changes, ".."), std::invalid_argument);
        CHECK_THROWS_AS(f.store.read_admin_key("../../../etc/settings"), std::invalid_argument);
    }
    SECTION("a seen that claims far more than there is")
    {
        write_entry(f.store, laptop, 2, {{"church", std::numeric_limits<std::int64_t>::max()}},
                    "limit", {{"bytes", 1}}, {{k_signed_as_admin, &f.admin()}});
        const auto m = f.members();
        CHECK(m.size_limit == 0);
        REQUIRE(m.waiting.size() == 1);
        CHECK(m.waiting[0].machine == laptop.machine);
    }
    // Whatever came, the church's next entry counts.
    f.log.set_size_limit(20, f.admin());
    INFO(describe(f.members()));
    CHECK(f.members().size_limit == 20);
}

TEST_CASE("A computer moves to a new machine id with its key alone, as itself, the id it left counting its files",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 3);
    f.log.set_role(laptop.machine, Role::Viewer, f.admin());
    f.log.set_key_holder(laptop.machine, true, f.admin());
    f.log.set_size_limit(5, f.admin());
    MemberLog(f.store, laptop, k_library).rename("Laptop");
    MemberLog(f.store, laptop, k_library).set_addresses({"10.0.0.9:8766"});
    const auto moved = moving(laptop);
    MemberLog(f.store, moved, k_library).move(laptop.machine, 3);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    const auto* left = m.find(laptop.machine);
    REQUIRE(left != nullptr);
    CHECK(left->removed);
    CHECK(m.may_have_written(laptop.machine, 3));
    CHECK_FALSE(m.may_have_written(laptop.machine, 4));
    const auto* now = m.find(moved.machine);
    REQUIRE(now != nullptr);
    CHECK_FALSE(now->removed);
    CHECK(now->role == Role::Viewer);
    CHECK(now->holds_admin_key);
    CHECK(now->has_edited);
    CHECK(now->name == "Laptop");
    CHECK(now->addresses == std::vector<std::string>{"10.0.0.9:8766"});
    CHECK(now->joined == left->joined);
    // A viewer's files from the start of its new id count no more than they
    // did under the one it left, from when it was made one.
    CHECK_FALSE(m.may_have_written(moved.machine, 1));
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{now});
    CHECK(m.size_limit == 5);
    const auto read = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(read.now() != nullptr);
    CHECK(seventhslide::sync::came_in_here(*read.now(), moved.machine));
    CHECK(seventhslide::sync::joined_here(*read.now(), moved.machine));
    // The gate lets the move in by the key it gives.
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        if (machine != moved.machine) {
            for (const auto n : f.store.sequences(Numbered::Members, machine)) {
                elsewhere.write(Numbered::Members, machine, n, f.store.read(Numbered::Members, machine, n));
            }
        }
    }
    CHECK_NOTHROW(Gate(read_members(elsewhere, k_library))
                      .member_entry(moved.machine, 1, f.store.read(Numbered::Members, moved.machine, 1)));
    check_everywhere(f.store);
}

TEST_CASE("A computer moves only from an id of its own on the list, and to a new one", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto office = who("office");
    f.admit(laptop);
    f.admit(office);

    SECTION("another computer's id")
    {
        const Identity thief{laptop.machine, "thief", office.key};
        write_move(f.store, thief, seen_in(f.store, ""));
        const auto m = f.members();
        CHECK(refused_for(m, moving(thief).machine, "not this computer's"));
        CHECK(m.find(moving(thief).machine) == nullptr);
        CHECK_FALSE(m.find(laptop.machine)->removed);
    }
    SECTION("an id off the list")
    {
        MemberLog(f.store, laptop, k_library).leave();
        CHECK_THROWS(MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0));
        write_move(f.store, laptop, seen_in(f.store, ""));
        const auto m = f.members();
        CHECK(refused_for(m, moving(laptop).machine, "off the list"));
        CHECK(m.find(moving(laptop).machine) == nullptr);
    }
    SECTION("once: asked again, its move is there")
    {
        for (int i = 0; i < 2; ++i) {
            MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0);
        }
        CHECK(f.store.sequences(Numbered::Members, moving(laptop).machine) == std::vector<std::int64_t>{1});
    }
    SECTION("to one that does not follow its own")
    {
        const auto elsewhere = moving(moving(laptop));
        CHECK_THROWS_AS(MemberLog(f.store, elsewhere, k_library).move(laptop.machine, 0), std::logic_error);
        CHECK(f.store.sequences(Numbered::Members, elsewhere.machine).empty());
        write_entry(f.store, elsewhere, 1, seen_in(f.store, ""), "move",
                    {{"computer", {{"machine", elsewhere.machine}, {"key", laptop.key.public_key().base64()}}},
                     {"from", laptop.machine},
                     {"files_kept", 0}},
                    {});
        const auto m = f.members();
        CHECK(refused_for(m, elsewhere.machine, "not the one it moves to"));
        CHECK(m.find(elsewhere.machine) == nullptr);
        CHECK_FALSE(m.find(laptop.machine)->removed);
    }
}

TEST_CASE("What an admin did to a computer apart from its move holds for the id it moved to, whichever is placed "
          "first",
          "[sync][members]")
{
    // The office, not having heard of the laptop moving, makes it a viewer
    // holding the admin key, having two of its files where it had three.
    const auto check = [](bool move_first) {
        Founded f;
        auto office = who("office");
        auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        f.wrote(laptop.machine, 3);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / office.machine);
        copy_entries(f.store, at_office);
        for (std::int64_t n = 1; n <= 2; ++n) {
            at_office.write(Numbered::Changes, laptop.machine, n, "{}");
        }
        if (move_first) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, laptop);
        }
        MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 3);
        MemberLog(at_office, office, k_library).set_role(laptop.machine, Role::Viewer, f.admin());
        MemberLog(at_office, office, k_library).set_key_holder(laptop.machine, true, f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        const auto* now = m.find(moving(laptop).machine);
        REQUIRE(now != nullptr);
        CHECK_FALSE(now->removed);
        CHECK(now->role == Role::Viewer);
        CHECK(now->holds_admin_key);
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.may_have_written(laptop.machine, 2));
        CHECK_FALSE(m.may_have_written(laptop.machine, 3));
        CHECK_FALSE(m.may_have_written(moving(laptop).machine, 1));
        check_everywhere(f.store);
    };
    SECTION("the move placed first")
    {
        check(true);
    }
    SECTION("the office's entries placed first")
    {
        check(false);
    }
}

TEST_CASE("A computer removed while it was apart stays removed, whichever is placed first", "[sync][members]")
{
    const auto check = [](bool move_first) {
        Founded f;
        auto office = who("office");
        auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / office.machine);
        copy_entries(f.store, at_office);
        if (move_first) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, laptop);
        }
        MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0);
        MemberLog(at_office, office, k_library).remove(laptop.machine, f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.find(moving(laptop).machine) == nullptr);
        CHECK(m.on_list(laptop.key.public_key()).empty());
        CHECK(refused_for(m, moving(laptop).machine, "removal"));
        check_everywhere(f.store);
    };
    SECTION("the move placed first")
    {
        check(true);
    }
    SECTION("the removal placed first")
    {
        check(false);
    }
}

TEST_CASE("A computer moving keeps of the id it leaves only the change files the snapshot it takes holds",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote(laptop.machine, 5);
    // Let go of past what the snapshot holds here, or not: the same.
    const auto dropped = GENERATE(std::int64_t{0}, std::int64_t{2}, std::int64_t{4});
    if (dropped > 0) {
        f.store.drop_changes_through(laptop.machine, dropped);
    }
    MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 2);
    const auto m = f.members();
    CHECK(m.may_have_written(laptop.machine, 2));
    CHECK_FALSE(m.may_have_written(laptop.machine, 3));
}

TEST_CASE("A computer is turned away when an entry of its own was refused or cancelled, not while its join waits",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    // Its join saw an entry not here yet: it waits.
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    copy_entries(f.store, elsewhere);
    MemberLog(elsewhere, f.church, k_library).set_size_limit(1, f.admin());
    join(elsewhere, laptop,
         read_invite(MemberLog(elsewhere, f.church, k_library).invite(Role::Editor, k_expires, f.admin())));
    for (const auto n : elsewhere.sequences(Numbered::Members, laptop.machine)) {
        f.store.write(Numbered::Members, laptop.machine, n, elsewhere.read(Numbered::Members, laptop.machine, n));
    }
    auto m = f.members();
    REQUIRE(m.find(laptop.machine) == nullptr);
    REQUIRE_FALSE(m.waiting.empty());
    CHECK_FALSE(m.turned_away(laptop.machine));
    // The church removed it, and its move made apart from that is cancelled.
    copy_entries(elsewhere, f.store);
    REQUIRE(f.members().find(laptop.machine) != nullptr);
    CHECK_FALSE(f.members().turned_away(laptop.machine));
    seventhslide::test::TempDir moved_dir;
    FolderStore at_laptop(moved_dir.path / "sync");
    copy_entries(f.store, at_laptop);
    f.log.remove(laptop.machine, f.admin());
    MemberLog(at_laptop, moving(laptop), k_library).move(laptop.machine, 0);
    copy_entries(at_laptop, f.store);
    m = f.members();
    CHECK(m.turned_away(laptop.machine));
    CHECK(m.find(moving(laptop).machine) == nullptr);
    CHECK(m.turned_away(moving(laptop).machine));
    CHECK_FALSE(m.turned_away("church"));
}

namespace {

using Counts = std::map<std::string, std::int64_t>;

/// ``f``'s church removes ``machine``, or makes it a viewer, having ``held``.
void end_with(Founded& f, const std::string& machine, const Counts& held, bool removed = true)
{
    seventhslide::sync::MemberLog church(f.store, f.church, k_library);
    if (removed) {
        church.remove(machine, held, f.admin());
    } else {
        church.set_role(machine, Role::Viewer, held, f.admin());
    }
}

/// The label of ``by``'s change file ``at``, made on top of ``seen``.
seventhslide::sync::FileLabel made_on(const std::string& by, std::int64_t at, const Counts& seen)
{
    seventhslide::sync::FileLabel out;
    out.file = {by, at};
    out.seen = seen;
    return out;
}

}  // namespace

TEST_CASE("Of what an admin's computer had when it took a computer off the list, others' files vouch for no more of "
          "that one's files than it had",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    Founded f;
    auto laptop = who("laptop");
    auto office = who("office");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(office);
    f.admit(pew, Role::Viewer);
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 3}, {office.machine, 2}}, removed);
    f.log.set_role(pew.machine, Role::Editor, f.admin());
    const auto m = f.members();
    CHECK(m.refused.empty());
    CHECK(m.counted(laptop.machine) == 3);
    // By a file it had, and by a later one.
    CHECK(m.claimed(laptop.machine, office.machine, 2, 5) == 3);
    CHECK(m.claimed(laptop.machine, office.machine, 3, 5) == 5);
    CHECK(m.claimed(laptop.machine, office.machine, 2, 1) == 1);
    // By a viewer made an editor after it: her files are all later.
    CHECK(m.claimed(laptop.machine, pew.machine, 1, 5) == 5);
    // Of the files the laptop had written by then: what they say of an editor
    // stands, and of any other computer, one not heard of yet too, no more
    // than the church had.
    CHECK(m.claimed(office.machine, laptop.machine, 3, 9) == 9);
    CHECK(m.claimed(pew.machine, laptop.machine, 3, 9) == 0);
    CHECK(m.claimed("nobody", laptop.machine, 3, 9) == 0);
    CHECK(m.claimed("nobody", office.machine, 2, 9) == 9);
    check_everywhere(f.store);
}

TEST_CASE("A file the list counted of a computer no editor, which an admin's computer lacked, vouches for no more of "
          "one taken off the list than that computer had",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto office = who("office");
    f.admit(laptop);
    f.admit(office);
    seventhslide::sync::MemberLog(f.store, office, k_library).leave(6);
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 3}, {office.machine, 5}});
    const auto m = f.members();
    CHECK(m.counted(office.machine) == 6);
    CHECK(m.claimed(laptop.machine, office.machine, 5, 9) == 3);
    CHECK(m.claimed(laptop.machine, office.machine, 6, 9) == 3);
    CHECK(m.claimed(laptop.machine, office.machine, 7, 9) == 9);
    check_everywhere(f.store);
}

TEST_CASE("A computer made a viewer changes nothing under the machine id it moves to, whatever it said before",
          "[sync][members]")
{
    // The laptop's fifth file says it was made on top of many files of the id
    // the laptop moves to. The church has that file, and has heard of the move
    // or not.
    const auto heard = GENERATE(true, false);
    const auto move_first = GENERATE(true, false);
    CAPTURE(heard, move_first);
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto moved = moving(laptop);
    seventhslide::test::TempDir dir;
    FolderStore at_laptop(dir.path / "sync");
    copy_entries(f.store, at_laptop);
    if (!move_first) {
        rename_often(at_laptop, laptop);
    }
    seventhslide::sync::MemberLog(at_laptop, moved, k_library).move(laptop.machine, 5);
    if (heard) {
        copy_entries(at_laptop, f.store);
    }
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 5}}, false);
    copy_entries(at_laptop, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    REQUIRE(m.find(moved.machine) != nullptr);
    CHECK(m.find(moved.machine)->role == Role::Viewer);
    CHECK(m.counted(moved.machine) == 0);
    constexpr std::int64_t k_many = std::int64_t{1} << 40;
    seventhslide::sync::Vouches vouches(f.store);
    vouches.add(made_on(laptop.machine, 5, {{moved.machine, k_many}}));
    CHECK(vouches.up_to(moved.machine, m) == 0);
    CHECK_FALSE(Gate(m, &vouches).may_count(moved.machine, 1));
    // An editor's file made on top of one does count it.
    vouches.add(made_on("church", 2, {{moved.machine, 2}}));
    CHECK(Gate(m, &vouches).counted(moved.machine) == 2);
    check_everywhere(f.store);
}

TEST_CASE("Each machine id of a computer an admin's entry is about counts to what the admin's computer had of it",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto moved = moving(laptop);
    seventhslide::sync::MemberLog(f.store, moved, k_library).move(laptop.machine, 5);
    const auto last = moving(moved);
    seventhslide::sync::MemberLog(f.store, last, k_library).move(moved.machine, 4);
    CHECK(f.members().counted(laptop.machine) == 5);
    CHECK(f.members().counted(moved.machine) == 4);
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 3}, {moved.machine, 2}, {last.machine, 1}}, removed);
    const auto m = f.members();
    CHECK(m.refused.empty());
    CHECK(m.counted(laptop.machine) == 3);
    CHECK(m.counted(moved.machine) == 2);
    CHECK(m.counted(last.machine) == 1);
    CHECK(m.claimed(laptop.machine, "church", 1, 5) == 3);
    CHECK(m.claimed(moved.machine, "church", 1, 5) == 2);
    CHECK(m.claimed(last.machine, "church", 1, 5) == 1);
    check_everywhere(f.store);
}

TEST_CASE("A computer that joined and holds nothing yet takes no computer off the list and invites none",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew);
    seventhslide::sync::MemberLog log(f.store, laptop, k_library);
    const auto nothing_yet = ContainsSubstring("nothing of the library yet");
    CHECK_THROWS_WITH(log.remove(pew.machine, {}, f.admin()), nothing_yet);
    CHECK_THROWS_WITH(log.set_role(pew.machine, Role::Viewer, {}, f.admin()), nothing_yet);
    CHECK_THROWS_WITH(log.invite(Role::Editor, k_expires, {}, f.admin()), nothing_yet);
    CHECK(f.store.sequences(Numbered::Members, laptop.machine) == std::vector<std::int64_t>{1});
    // The first computer founded the library, and has it.
    CHECK_NOTHROW(seventhslide::sync::MemberLog(f.store, f.church, k_library).remove(pew.machine, {}, f.admin()));
    CHECK(f.members().find(pew.machine)->removed);
}

TEST_CASE("A viewer's files all count once it is made an editor, but for one that was an editor before: that one "
          "moves first",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    CHECK(f.members().counted(pew.machine) == 0);

    SECTION("the first time, and again")
    {
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        CHECK(f.members().counted(pew.machine) == seventhslide::sync::k_all_files);
        CHECK_FALSE(f.members().find(pew.machine)->to_move());
        end_with(f, pew.machine, {{"church", 1}, {pew.machine, 4}}, false);
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        auto m = f.members();
        CHECK(m.counted(pew.machine) == 4);
        CHECK(m.find(pew.machine)->to_move());
        // Its word as an editor is what counts of the id it leaves, and the
        // list's count where that is more.
        const auto kept = GENERATE(std::int64_t{2}, std::int64_t{9});
        if (GENERATE(true, false)) {
            const auto moved = moving(pew);
            seventhslide::sync::MemberLog(f.store, moved, k_library).move(pew.machine, kept);
            m = f.members();
            CHECK(m.counted(moved.machine) == seventhslide::sync::k_all_files);
            CHECK_FALSE(m.find(moved.machine)->to_move());
        } else {
            seventhslide::sync::MemberLog(f.store, pew, k_library).leave(kept);
            m = f.members();
        }
        CHECK(m.counted(pew.machine) == std::max(kept, std::int64_t{4}));
    }
    SECTION("once it moved as a viewer")
    {
        const auto moved = moving(pew);
        seventhslide::sync::MemberLog(f.store, moved, k_library).move(pew.machine, 3);
        // As a viewer's word, it adds nothing.
        CHECK(f.members().counted(pew.machine) == 0);
        f.log.set_role(moved.machine, Role::Editor, f.admin());
        const auto m = f.members();
        CHECK(m.counted(moved.machine) == 0);
        CHECK(m.find(moved.machine)->to_move());
    }
    check_everywhere(f.store);
}

TEST_CASE("A computer made an editor by an entry that does not count is one that may have been an editor",
          "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto old_admin = f.admin();
    seventhslide::test::TempDir dir;
    FolderStore at_office(dir.path / "sync");

    SECTION("apart from the one that does: it moves first")
    {
        // Its writer was removed meanwhile, or never let on the list in the end.
        const auto cancelled = GENERATE(true, false);
        const auto invite = f.invited();
        if (cancelled) {
            join(f.store, office, invite);
        }
        copy_entries(f.store, at_office);
        if (!cancelled) {
            join(at_office, office, invite);
        }
        // Placed before the one that counts, and after it.
        if (GENERATE(true, false)) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, f.church);
        }
        MemberLog(at_office, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        if (cancelled) {
            f.log.remove(office.machine, f.admin());
        } else {
            f.log.withdraw_invite(invite.invite.id, f.admin());
        }
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine)->role == Role::Editor);
        CHECK(m.counted(pew.machine) == 0);
        CHECK(m.find(pew.machine)->to_move());
    }
    SECTION("by a computer made a viewer before it moved, or once it had")
    {
        f.admit(office);
        copy_entries(f.store, at_office);
        if (GENERATE(true, false)) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, f.church);
        }
        const auto moved = moving(office);
        MemberLog(at_office, moved, k_library).move(office.machine, 0);
        rename_often(at_office, moved);
        rename_often(at_office, moved);
        MemberLog(at_office, moved, k_library).set_role(pew.machine, Role::Editor, old_admin);
        f.log.set_role(office.machine, Role::Viewer, f.admin());
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(refused_for(m, moved.machine, "may not"));
        CHECK(m.counted(pew.machine) == 0);
        CHECK(m.find(pew.machine)->to_move());
    }
    SECTION("after the one that does: its files count as they did")
    {
        f.admit(office);
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        end_with(f, pew.machine, {{"church", 1}, {pew.machine, 50}}, false);
        copy_entries(f.store, at_office);
        MemberLog(at_office, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        f.log.replace_admin("roses of sharon", old_admin, k_quick);
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(refused_for(m, office.machine, "admin key replaced meanwhile"));
        CHECK(m.find(pew.machine)->role == Role::Viewer);
        CHECK(m.counted(pew.machine) == 50);
    }
    SECTION("with a key the list was never given: all its files count")
    {
        f.admit(office);
        MemberLog(f.store, office, k_library).set_role(pew.machine, Role::Editor, SigningKey::generate());
        CHECK(refused_for(f.members(), office.machine, "not signed by the library's admin key"));
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        CHECK_FALSE(f.members().find(pew.machine)->to_move());
    }
    SECTION("with a key its writer had seen ended: it moves first")
    {
        f.admit(office);
        const auto changed = f.log.replace_admin("roses of sharon", old_admin, k_quick);
        MemberLog(f.store, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        CHECK(refused_for(f.members(), office.machine, "not signed by the library's admin key"));
        f.log.set_role(pew.machine, Role::Editor, changed.admin);
        const auto m = f.members();
        CHECK(m.counted(pew.machine) == 0);
        CHECK(m.find(pew.machine)->to_move());
    }
    check_everywhere(f.store);
}

TEST_CASE("The files of a computer never let on the list are read by its key, and count once an editor's vouch for "
          "them",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const auto role = GENERATE(Role::Editor, Role::Signage);
    CAPTURE(role);
    const auto invite = f.invited(role);
    laptop = joining(laptop, invite);
    seventhslide::test::TempDir dir;
    FolderStore at_laptop(dir.path / "sync");
    copy_entries(f.store, at_laptop);
    // It joins, says its name and moves twice, its invite withdrawn meanwhile.
    std::vector ids{laptop};
    MemberLog(at_laptop, laptop, k_library).join(invite);
    MemberLog(at_laptop, laptop, k_library).rename("Laptop");
    if (role == Role::Editor) {
        for (int i = 0; i < 2; ++i) {
            const auto next = moving(ids.back());
            MemberLog(at_laptop, next, k_library).move(ids.back().machine, 2);
            ids.push_back(next);
        }
    }
    f.log.withdraw_invite(invite.invite.id, f.admin());
    copy_entries(at_laptop, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.never_on.size() == ids.size());
    seventhslide::sync::Vouches vouches(f.store);
    std::int64_t churchs = 0;
    for (const auto& id : ids) {
        CAPTURE(id.machine);
        CHECK(m.find(id.machine) == nullptr);
        CHECK(m.turned_away(id.machine));
        CHECK_FALSE(m.heads.contains(id.machine));
        REQUIRE(m.key_of(id.machine) != nullptr);
        CHECK(*m.key_of(id.machine) == laptop.key.public_key());
        CHECK(m.holds_library(id.machine) == (role == Role::Editor));

        seventhslide::sync::FileChanges file;
        file.file = {id.machine, 1};
        file.last = 1;
        file.counter = 1;
        file.records[{"songs", std::string(32, 'a')}].fields["title"].value = "Joy";
        const auto text = seventhslide::sync::write_change_file({k_library, "Laptop", "2026-12-25T10:00:00Z"}, file,
                                                                laptop.key);
        const Gate gate(m, &vouches);
        CHECK_FALSE(gate.may_count(id.machine, 1));
        if (role == Role::Editor) {
            CHECK(gate.changes(file.file, text).label.file == file.file);
        } else {
            CHECK_THROWS_WITH(gate.changes(file.file, text), ContainsSubstring("signage machine"));
        }
        vouches.add(made_on("church", ++churchs, {{id.machine, 1}}));
        CHECK(gate.may_count(id.machine, 1) == (role == Role::Editor));
        CHECK_FALSE(gate.may_count(id.machine, 2));
    }
    check_everywhere(f.store);
}

TEST_CASE("Nobody but its own computer makes a machine id known", "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    const auto heads = f.members().heads;
    auto stranger = who("stranger");

    SECTION("by a move of another's id")
    {
        const Identity posing{ada.machine, "stranger", stranger.key};
        const auto before_adas = GENERATE(true, false);
        if (before_adas) {
            write_move(f.store, posing, json::object());
        }
        MemberLog(f.store, moving(ada), k_library).move(ada.machine, 0);
        if (!before_adas) {
            write_move(f.store, posing, json::object());
        }
        stranger = moving(posing);
        CHECK(f.members().find(moving(ada).machine)->key == ada.key.public_key());
    }
    SECTION("by a join of an invite an admin key of its own signed")
    {
        auto invite = f.invited().invite;
        const auto forged = read_invite(seventhslide::sync::invite_code(invite, SigningKey::generate()));
        join_by_hand(f.store, stranger, forged);
    }
    SECTION("by a join of an invite used already, as it had seen")
    {
        const auto invite = f.invited();
        auto pew = who("pew");
        join(f.store, pew, invite);
        join_by_hand(f.store, stranger, invite, seen_in(f.store, ""));
        CHECK(refused_for(f.members(), stranger.machine, "used already"));
    }
    SECTION("by a join with another's key")
    {
        const auto invite = f.invited();
        stranger.machine = joining(ada, invite).machine;
        write_entry(f.store, stranger, 1, seen_in(f.store, ""), "join",
                    seventhslide::test::join_fields({stranger.machine, "x", ada.key}, invite),
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
        CHECK(refused_for(f.members(), stranger.machine, "not signed by the computer it adds"));
    }
    SECTION("by a join of an invite to another library")
    {
        auto invite = f.invited().invite;
        invite.library = std::string(32, 'f');
        join_by_hand(f.store, stranger, read_invite(seventhslide::sync::invite_code(invite, f.admin())));
    }
    SECTION("by founding a library founded already")
    {
        const auto key = SigningKey::generate();
        write_entry(f.store, stranger, 1, json::object(), "found",
                    {{"computer", {{"machine", stranger.machine}, {"key", stranger.key.public_key().base64()}}},
                     {"admin", key.public_key().base64()},
                     {"recovery", key.public_key().base64()}},
                    {{k_signed_as_admin, &key}});
        CHECK(refused_for(f.members(), "stranger", "founded already"));
    }
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.key_of(stranger.machine) == nullptr);
    CHECK(m.never_on.empty());
    CHECK_FALSE(m.heads.contains(stranger.machine));
    CHECK(m.heads.at(ada.machine) == heads.at(ada.machine));
    // The gate waits for whoever that is.
    CHECK_THROWS_AS(Gate(m).changes({stranger.machine, 1}, "{}"), seventhslide::sync::NotYet);
    check_everywhere(f.store);
}

TEST_CASE("A founding is signed by the admin key it gives, and gives a recovery key", "[sync][members]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    const auto pc = who("pc");
    const auto admin = SigningKey::generate();
    json fields{{"computer", {{"machine", pc.machine}, {"key", pc.key.public_key().base64()}, {"name", "PC"}}},
                {"admin", admin.public_key().base64()}};
    const bool signs = GENERATE(true, false);
    CAPTURE(signs);
    if (signs) {
        write_entry(store, pc, 1, json::object(), "found", fields, {{k_signed_as_admin, &admin}});
    } else {
        fields["recovery"] = SigningKey::generate().public_key().base64();
        write_entry(store, pc, 1, json::object(), "found", fields, {});
    }
    const auto m = read_members(store, k_library);
    CHECK_FALSE(m.founded());
    CHECK(m.key_of(pc.machine) == nullptr);
}

TEST_CASE("The list is given an admin key by an entry that one it was given before signed, or its recovery code",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    const auto code = seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    const auto own = SigningKey::generate();
    const auto given = SigningKey::generate();
    const json gives{{"admin", given.public_key().base64()}, {"recovery", own.public_key().base64()}};

    SECTION("the code")
    {
        write_entry(f.store, ada, 2, seen_in(f.store, ada.machine), "admin", gives,
                    {{seventhslide::sync::k_signed_as_recovery, &*code}});
        CHECK(f.members().admins.contains(given.public_key()));
    }
    SECTION("not a password of its writer's own")
    {
        write_entry(f.store, ada, 2, seen_in(f.store, ada.machine), "admin", {{"admin", given.public_key().base64()}},
                    {{k_signed_as_admin, &own}});
        CHECK_FALSE(f.members().admins.contains(given.public_key()));
    }
    SECTION("nor a code of its writer's own, whatever gave it")
    {
        // The code gives a new code only together with a new password.
        if (GENERATE(true, false)) {
            write_entry(f.store, ada, 2, seen_in(f.store, ada.machine), "recovery",
                        {{"recovery", own.public_key().base64()}},
                        {{seventhslide::sync::k_signed_as_recovery, &*code}});
        } else {
            MemberLog(f.store, ada, k_library).rename("Ada");
        }
        write_entry(f.store, ada, 3, seen_in(f.store, ada.machine), "admin", gives,
                    {{seventhslide::sync::k_signed_as_recovery, &own}});
        CHECK_FALSE(f.members().admins.contains(given.public_key()));
    }
}

TEST_CASE("An admin's computer has another's files up to the first that is missing", "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    f.wrote(ada.machine, 3);
    f.store.write(Numbered::Changes, ada.machine, 5, "{}");
    CHECK(seventhslide::sync::files_here(f.store, f.members()) == Counts{{ada.machine, 3}});
}

TEST_CASE("A computer that joins again by an invite made once it was removed keeps the files its removal counted",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto office = who("office");
    f.admit(ada);
    f.admit(office);
    const auto left = ada.machine;
    end_with(f, left, {{"church", 1}, {left, 10}});
    // The office has fewer of them.
    seventhslide::sync::MemberLog offices(f.store, office, k_library);
    join(f.store, ada, read_invite(offices.invite(Role::Editor, k_expires, {{"church", 1}, {left, 4}}, f.admin())));
    const auto m = f.members();
    INFO(describe(m));
    REQUIRE(m.find(ada.machine) != nullptr);
    CHECK(m.counted(left) == 10);
}

TEST_CASE("An entry after a machine id's first adds nobody under it, whoever signs it", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    auto stranger = who("stranger");
    const auto invite = f.invited();
    // The stranger's, under the laptop's id; and the laptop's own.
    const Identity posing{laptop.machine, "stranger", stranger.key};
    const auto& by = GENERATE(true, false) ? posing : laptop;
    write_entry(f.store, by, 2, seen_in(f.store, laptop.machine), "join",
                seventhslide::test::join_fields(by, invite),
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(refused_for(m, laptop.machine, "its own first entry"));
    CHECK(m.find(laptop.machine)->key == laptop.key.public_key());
    CHECK(m.may_write(laptop.machine));
    CHECK(m.invites_used.size() == 1);
    check_everywhere(f.store);
}

TEST_CASE("A snapshot vouches by its counts and by what it says each file in it was made on top of, while its writer "
          "may write one",
          "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto laptop = who("laptop");
    auto ben = who("ben");
    f.admit(office);
    f.admit(laptop);
    f.admit(ben);
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 1}});
    end_with(f, ben.machine, {{"church", 1}});

    seventhslide::sync::SnapshotLabel label;
    label.machine = office.machine;
    label.files["church"] = {.count = 2, .stamp = {}, .built_on = {{ben.machine, 7}}};
    label.files[laptop.machine] = {.count = 4, .stamp = {}, .built_on = {{ben.machine, 9}}};
    label.files[office.machine] = {.count = 3, .stamp = {}, .built_on = {}};
    seventhslide::sync::Vouches vouches(f.store);
    vouches.add(label);
    // The church had this file as it removed ben, having none of ben's.
    label.files = {{"church", {.count = 1, .stamp = {}, .built_on = {{ben.machine, 12}}}}};
    vouches.add(label);
    auto m = f.members();
    CHECK(vouches.up_to(laptop.machine, m) == 4);
    // The laptop's fourth file is no file the list counts, whoever vouches for
    // it: what it was made on top of is not taken from it.
    CHECK(vouches.up_to(ben.machine, m) == 7);
    // No computer vouches for its own.
    end_with(f, office.machine, {{"church", 1}, {office.machine, 1}}, false);
    f.log.set_role(office.machine, Role::Editor, f.admin());
    m = f.members();
    REQUIRE(m.may_write(office.machine));
    CHECK(vouches.up_to(office.machine, m) == 0);
    end_with(f, office.machine, {{"church", 1}, {office.machine, 1}});
    m = f.members();
    CHECK_FALSE(m.find(office.machine)->to_move());
    CHECK(vouches.up_to(office.machine, m) == 0);
    CHECK(vouches.up_to(laptop.machine, m) == 0);
    CHECK(vouches.up_to(ben.machine, m) == 0);
}

TEST_CASE("A computer's files vouch by what each was made on top of, as far as they count", "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto laptop = who("laptop");
    f.admit(office);
    f.admit(laptop);
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 1}});
    end_with(f, office.machine, {{"church", 1}, {laptop.machine, 1}});
    seventhslide::sync::Vouches vouches(f.store);
    // The church removed the office having none of its files, and none vouches for its writer's.
    vouches.add(made_on(office.machine, 1, {{laptop.machine, 5}}));
    vouches.add(made_on(laptop.machine, 1, {{laptop.machine, 5}}));
    CHECK(vouches.up_to(laptop.machine, f.members()) == 0);
    vouches.add(made_on("church", 2, {{laptop.machine, 3}}));
    vouches.add(made_on("church", 3, {{laptop.machine, 2}}));
    CHECK(vouches.up_to(laptop.machine, f.members()) == 3);
}

TEST_CASE("A sync folder's listings say what is there, nothing for what is not, and throw when they cannot",
          "[sync][members]")
{
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    // Nothing there yet: nothing listed.
    CHECK(store.machines(Numbered::Members).empty());
    CHECK(store.sequences(Numbered::Changes, "church").empty());
    CHECK(store.admin_keys().empty());
    CHECK(store.snapshots().empty());
    CHECK(store.parts().empty());
    CHECK(store.dropped_through("church") == 0);

    store.write(Numbered::Members, "church", 1, "{}");
    store.write(Numbered::Changes, "church", 1, "{}");
    store.write(Numbered::Changes, "church", 2, "{}");
    const auto members = dir.path / "sync" / "members";
    // A link to nothing, or a folder gone as it is listed, is not there.
    std::error_code ec;
    std::filesystem::create_directory_symlink(dir.path / "nowhere", members / "gone", ec);
    CHECK(store.machines(Numbered::Members) == std::vector<std::string>{"church"});

    // A folder where the list is, as a file: not a list to be read as empty.
    std::filesystem::rename(members, dir.path / "aside");
    seventhslide::test::write_file_bytes(members, "");
    CHECK_THROWS_AS(store.machines(Numbered::Members), StoreUnreadable);
    std::filesystem::remove(members);
    std::filesystem::rename(dir.path / "aside", members);

    // How far change files were let go of, damaged: not read as none.
    const auto dropped = dir.path / "sync" / "changes" / "church" / "dropped";
    seventhslide::test::write_file_bytes(dropped, "1x");
    CHECK_THROWS_WITH(store.dropped_through("church"), ContainsSubstring(dropped.string()));
    CHECK_THROWS_AS(store.drop_changes_through("church", 1), StoreUnreadable);
    CHECK(store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
    seventhslide::test::write_file_bytes(dropped, "1\n");
    CHECK(store.dropped_through("church") == 1);

#if !defined(_WIN32)
    seventhslide::test::UnlistableFolder unlistable(members / "church");
    if (!unlistable.unlistable()) {
        SKIP("Permissions do not stop this user from listing a folder");
    }
    CHECK(store.machines(Numbered::Members) == std::vector<std::string>{"church"});
    CHECK_THROWS_WITH(store.sequences(Numbered::Members, "church"), ContainsSubstring((members / "church").string()));
    unlistable.restore();
    seventhslide::test::UnlistableFolder all(members);
    REQUIRE(all.unlistable());
    CHECK_THROWS_AS(store.machines(Numbered::Members), StoreUnreadable);
#endif
}

#if !defined(_WIN32)
TEST_CASE("A member list that cannot be read now decides nothing: its last read is shown, and why not",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    const auto before = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(before.now() != nullptr);
    REQUIRE(before.unreadable().empty());
    REQUIRE(before.now()->find(laptop.machine) != nullptr);

    // A new computer's entry that will not read, written through another
    // store on the folder: none of it is known to this one.
    auto pew = who("pew");
    FolderStore elsewhere(f.dir.path / "sync");
    join(elsewhere, pew, read_invite(code));
    const auto entry = f.dir.path / "sync" / "members" / pew.machine / "0000000001.json";
    REQUIRE(std::filesystem::exists(entry));
    {
        seventhslide::test::UnreadableFile unreadable(entry);
        if (!unreadable.unreadable()) {
            SKIP("Permissions do not stop this user from reading a file");
        }
        const auto read = seventhslide::sync::member_list(f.store, k_library);
        CHECK(read.now() == nullptr);
        CHECK_THAT(read.unreadable(), ContainsSubstring(entry.string()));
        CHECK_THAT(read.unreadable(), ContainsSubstring("can't be read"));
        // As last read: with the laptop, without the pew.
        CHECK(read.known().find(laptop.machine) != nullptr);
        CHECK(read.known().find(pew.machine) == nullptr);
        CHECK(read.known().heads == before.now()->heads);
        CHECK(read.entries() == before.entries());
        CHECK_THROWS_AS(read_members(f.store, k_library), StoreUnreadable);
    }
    const auto after = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(after.now() != nullptr);
    CHECK(after.unreadable().empty());
    CHECK(after.now()->find(pew.machine) != nullptr);

    // Nor while the list's folder cannot be listed.
    seventhslide::test::UnlistableFolder unlistable(f.dir.path / "sync" / "members");
    REQUIRE(unlistable.unlistable());
    const auto unlisted = seventhslide::sync::member_list(f.store, k_library);
    CHECK(unlisted.now() == nullptr);
    CHECK_THAT(unlisted.unreadable(), ContainsSubstring((f.dir.path / "sync" / "members").string()));
    CHECK(unlisted.known().find(pew.machine) != nullptr);
}
#endif

#if !defined(_WIN32)
// The fonts and Bibles shipped with the program are copied into a library
// only where it was made (``SyncController``): a store that has not read the
// list whole yet knows of no join entry, which must not read as "made here".
TEST_CASE("Whether a library was made here is not known while its list cannot be read", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    // As a store opened anew, before it has read the list.
    FolderStore fresh(f.dir.path / "sync");
    {
        seventhslide::test::UnlistableFolder unlistable(f.dir.path / "sync" / "members");
        if (!unlistable.unlistable()) {
            SKIP("Permissions do not stop this user from listing a folder");
        }
        const auto unread = seventhslide::sync::member_list(fresh, k_library);
        CHECK(!seventhslide::sync::made_here(unread, laptop.machine).has_value());
        CHECK(!seventhslide::sync::made_here(unread, "church").has_value());
    }
    const auto read = seventhslide::sync::member_list(fresh, k_library);
    CHECK(seventhslide::sync::made_here(read, laptop.machine) == std::optional(false));
    CHECK(seventhslide::sync::made_here(read, "church") == std::optional(true));
}
#endif
