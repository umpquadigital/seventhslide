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
using seventhslide::sync::MemberLog;
using seventhslide::sync::Members;
using seventhslide::sync::Numbered;
using seventhslide::sync::read_invite;
using seventhslide::sync::read_members;
using seventhslide::sync::Role;
using seventhslide::sync::seal;
using seventhslide::sync::StoreUnreadable;
using seventhslide::sync::unseal;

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

/// ``computer`` under machine id ``machine``: the same computer, joining
/// again.
Identity again_as(const Identity& computer, const std::string& machine)
{
    return {machine, computer.computer, computer.key};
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
    void admit(const Identity& computer, Role role = Role::Editor)
    {
        MemberLog(store, computer, k_library).join(read_invite(log.invite(role, k_expires, admin())));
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
    MemberLog(writer, who("laptop"), k_library)
        .join(read_invite(log.invite(Role::Editor, k_expires, founded.admin)));
    const auto joined = read_members(reader, k_library);
    REQUIRE(joined.find("laptop") != nullptr);
    CHECK(joined.find("laptop")->role == Role::Editor);
    CHECK(member_reads() == 3);

    // One set aside is gone from the list, with nothing read.
    writer.set_aside(Numbered::Members, "laptop", 1);
    CHECK(read_members(reader, k_library).find("laptop") == nullptr);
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
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    const auto m = f.members();
    CHECK(m.refused.empty());
    REQUIRE(m.members.size() == 3);
    CHECK(m.find("laptop")->role == Role::Editor);
    CHECK(m.find("laptop")->key == laptop.key.public_key());
    CHECK(m.find("pew")->role == Role::Viewer);
    CHECK(m.may_write("laptop"));
    CHECK_FALSE(m.may_write("pew"));
    CHECK_FALSE(m.may_have_written("pew", 1));
    // When each joined, as its join entry says; the first, when it founded it.
    for (const auto* machine : {"church", "laptop", "pew"}) {
        const auto& joined = m.find(machine)->joined;
        CHECK(joined.size() == 20);
        CHECK(joined <= seventhslide::sync::now_utc());
    }
    CHECK(m.find("church")->founded);
    CHECK_FALSE(m.find("laptop")->founded);
    CHECK_FALSE(m.find("pew")->founded);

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
        const auto server = who("server");
        f.admit(server, Role::Viewer);
        f.log.set_key_holder("server", true, f.admin());
        MemberLog(f.store, server, k_library).set_addresses({"church.example.org:7433"});
        const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
        REQUIRE(invite.invite.through.size() == 1);
        CHECK(invite.invite.through[0].machine == "server");
        CHECK(invite.invite.through[0].key == server.key.public_key());
        CHECK(invite.invite.through[0].addresses == std::vector<std::string>{"church.example.org:7433"});
        CHECK(f.members().find("server")->role == Role::Viewer);
        CHECK(f.members().find("server")->holds_admin_key);
        // It holds the library, and writes none of it.
        CHECK_FALSE(f.members().may_write("server"));
        CHECK_FALSE(f.members().may_have_written("server", 1));
    }
    SECTION("an expired invite, and one for another library")
    {
        const auto code = f.log.invite(Role::Editor, k_expired, f.admin());
        MemberLog late(f.store, who("late"), k_library);
        CHECK_THROWS_WITH(late.join(read_invite(code)), ContainsSubstring("expired"));
        MemberLog other(f.store, who("other"), "ffffffffffffffffffffffffffffffff");
        CHECK_THROWS_WITH(other.join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin()))),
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
        MemberLog(f.store, who("intruder"), k_library).join(read_invite(code));
        const auto after = f.members();
        CHECK(after.find("intruder") == nullptr);
        REQUIRE(after.refused.size() == 1);
        CHECK(after.refused[0].machine == "intruder");
        CHECK_THAT(after.refused[0].why, ContainsSubstring("admin key"));
    }
    SECTION("a machine id joins once, and is never two computers")
    {
        f.admit(laptop);
        CHECK(f.members().members.size() == 3);
        f.admit({"laptop", "Laptop (reinstalled)", SigningKey::generate()});
        const auto after = f.members();
        CHECK(after.find("laptop")->key == laptop.key.public_key());
        CHECK_FALSE(after.find("laptop")->removed);
        REQUIRE(after.refused.size() == 2);
        CHECK(after.refused[0].why == "a machine id joins once");
        CHECK(after.refused[1].why == "a machine id joins once");
    }
}

TEST_CASE("A join written before its computer had the list comes after what the invite saw",
          "[sync][members]")
{
    // The founder's id sorts after the joining computer's, and the password
    // changed before the invite: the join must still come after both.
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    FolderStore church_store{dir.path / "church"};
    const auto church = who("zz-church");
    MemberLog church_log{church_store, church, k_library};
    const auto founded = church_log.found(k_passphrase, k_quick);
    const auto changed = church_log.replace_admin("consider the ravens now", founded.admin, k_quick);
    const auto code = church_log.invite(Role::Editor, k_expires, changed.admin);
    CHECK(read_invite(code).invite.seen == std::map<std::string, std::int64_t>{{"zz-church", 2}});

    // The laptop writes its join into a store with nothing else in it yet.
    FolderStore laptop_store{dir.path / "laptop"};
    const auto laptop = who("aa-laptop");
    MemberLog(laptop_store, laptop, k_library).join(read_invite(code));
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
        REQUIRE(m.find("aa-laptop") != nullptr);
        CHECK(m.find("aa-laptop")->role == Role::Editor);
    }
}

TEST_CASE("A computer takes itself off the list, viewer or editor, its work kept",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    f.wrote("laptop", 3);
    MemberLog(f.store, laptop, k_library).leave();
    MemberLog(f.store, pew, k_library).leave();
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find("laptop")->removed);
    CHECK(m.find("laptop")->files_kept == 3);
    CHECK(m.find("pew")->removed);
    CHECK(m.may_have_written("laptop", 3));
    CHECK_FALSE(m.may_have_written("laptop", 4));
    // Once off, it leaves no second time.
    CHECK_THROWS(MemberLog(f.store, laptop, k_library).leave());
    // No other computer can take one off in its name: the entry must be
    // signed by the computer that leaves.
    const auto office = who("office");
    f.admit(office);
    const Identity forged{"office", "office", SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, "office"), "leave", json{{"files_kept", 0}}, {});
    const auto after = f.members();
    CHECK_FALSE(after.find("office")->removed);
    CHECK(refused_for(after, "office", "not that computer's"));
}

TEST_CASE("A computer gives itself a new name on the list, viewer or editor, and no other can",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    MemberLog(f.store, laptop, k_library).rename("Pastor's Laptop");
    MemberLog(f.store, pew, k_library).rename("Stage Display");
    MemberLog(f.store, laptop, k_library).rename("Pastor's Laptop (2)");
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    // The later of its names counts; nothing else about it changes.
    CHECK(m.find("laptop")->name == "Pastor's Laptop (2)");
    CHECK(m.find("laptop")->role == Role::Editor);
    CHECK(m.find("pew")->name == "Stage Display");
    CHECK(m.find("pew")->role == Role::Viewer);

    // No other computer can rename one: the entry must be signed by the
    // computer it names, which is the computer that wrote it.
    const auto office = who("office");
    f.admit(office);
    const Identity forged{"office", "office", SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, "office"), "name", json{{"name", "Mine"}}, {});
    const auto after = f.members();
    CHECK(after.find("office")->name == "office");
    CHECK(refused_for(after, "office", "not that computer's"));

    // Off the list, it names itself no more.
    MemberLog(f.store, laptop, k_library).leave();
    CHECK_THROWS(MemberLog(f.store, laptop, k_library).rename("Gone"));
}

TEST_CASE("A name no computer may go by is refused on the list, and a computer joining by one is let in unnamed",
          "[sync][members]")
{
    Founded f;
    const auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    MemberLog(f.store, pew, k_library).rename("Stage Display");
    // A terminal's escape, a line break, a name past the longest: each
    // refused, and the name before stands.
    const std::vector<std::string> bad{"\x1b]52;c;cm0gLXJmIH4K\x07", "Stage\nDisplay",
                                       std::string(seventhslide::sync::k_longest_computer_name + 1, 'a')};
    std::int64_t sequence = 2;
    for (const auto& name : bad) {
        write_entry(f.store, pew, ++sequence, seen_in(f.store, "pew"), "name", json{{"name", name}}, {});
    }
    const auto m = f.members();
    CHECK(m.find("pew")->name == "Stage Display");
    CHECK(std::ranges::count_if(m.refused, [](const Members::Refused& r) {
              return r.machine == "pew" && std::string_view(r.why).find("not one a computer may go by") != std::string_view::npos;
          }) == 3);
    CHECK_THROWS_AS(MemberLog(f.store, pew, k_library).rename(bad.front()), std::invalid_argument);
    CHECK_NOTHROW(MemberLog(f.store, pew, k_library).rename(std::string(seventhslide::sync::k_longest_computer_name, 'a')));

    // One joining by such a name is let in, under none.
    const auto laptop = who("laptop");
    const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    write_entry(f.store, laptop, 1, json(invite.invite.seen), "join",
                {{"computer", {{"machine", "laptop"}, {"key", laptop.key.public_key().base64()}, {"name", bad.front()}}},
                 {"invite", invite.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    const auto joined = f.members();
    INFO(describe(joined));
    REQUIRE(joined.find("laptop") != nullptr);
    CHECK(joined.find("laptop")->name.empty());
    // A computer writes its own name as it may go by it.
    const Identity office{"office", "Office\x1b[2J", SigningKey::generate()};
    f.admit(office);
    REQUIRE(f.members().find("office") != nullptr);
    CHECK(f.members().find("office")->name == "Office[2J");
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
    const auto laptop = who("laptop");
    const auto hall = who("hall");
    const auto stage = who("stage");
    const auto pew = who("pew");
    f.admit(laptop);
    f.admit(hall);
    f.admit(stage);
    f.admit(pew, Role::Viewer);
    const auto server = who("server");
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
    CHECK(m.find("laptop")->addresses == std::vector<std::string>{"192.168.1.20:8766"});
    CHECK(m.find("hall")->addresses == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    CHECK(m.find("server")->addresses == std::vector<std::string>{"sync.church.example.org:7433"});
    CHECK(m.find("church")->addresses.empty());

    // The invite names each one that takes connections, the church not.
    const auto machines_in = [](const seventhslide::sync::SignedInvite& invite) {
        std::vector<std::string> out;
        for (const auto& c : invite.invite.through) {
            out.push_back(c.machine);
        }
        return out;
    };
    const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    CHECK(machines_in(invite) == std::vector<std::string>{"hall", "laptop", "server", "stage"});
    CHECK(invite.invite.through[1].key == laptop.key.public_key());
    CHECK(invite.invite.through[1].addresses == std::vector<std::string>{"192.168.1.20:8766"});

    // A viewer says so too: it is a computer always on, that keeps the library
    // for the others, as often as not.
    MemberLog(f.store, pew, k_library).set_addresses({"192.168.1.50:8766"});
    CHECK(f.members().find("pew")->addresses == std::vector<std::string>{"192.168.1.50:8766"});
    CHECK(f.members().refused.empty());

    // Its role changing leaves them as they are.
    f.log.set_role("hall", Role::Viewer, f.admin());
    CHECK(f.members().find("hall")->addresses
          == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    f.log.set_role("hall", Role::Editor, f.admin());
    CHECK(f.members().find("hall")->addresses
          == std::vector<std::string>{"192.168.1.30:8766", "[fd00::30]:8766"});
    MemberLog(f.store, hall, k_library).set_addresses({});
    MemberLog(f.store, pew, k_library).set_addresses({});

    // None, and it is named no more; nor once it is off the list.
    MemberLog(f.store, laptop, k_library).set_addresses({});
    MemberLog(f.store, stage, k_library).leave();
    const auto later = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    CHECK(machines_in(later) == std::vector<std::string>{"server"});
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
    const auto office = who("office");
    f.admit(office);
    const Identity forged{"office", "office", SigningKey::generate()};
    write_entry(f.store, forged, 2, seen_in(f.store, "office"), "addresses",
                json{{"addresses", {"203.0.113.9:8766"}}}, {});
    write_entry(f.store, laptop, 4, seen_in(f.store, "laptop"), "addresses",
                json{{"addresses", {"not an address"}}}, {});
    const auto after = f.members();
    CHECK(after.find("office")->addresses.empty());
    CHECK(refused_for(after, "office", "not that computer's"));
    CHECK(after.find("laptop")->addresses.empty());
    CHECK(refused_for(after, "laptop", "an address is not one"));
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
    CHECK_FALSE(read_invite(f.log.invite(Role::Viewer, k_expires, f.admin())).invite.from.has_value());
}

TEST_CASE("Roles change, and nothing about a removed computer counts after", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 3);

    f.log.set_role("laptop", Role::Viewer, f.admin());
    auto m = f.members();
    CHECK(m.find("laptop")->role == Role::Viewer);
    CHECK(m.find("laptop")->files_kept == 3);
    CHECK(m.may_have_written("laptop", 3));
    CHECK_FALSE(m.may_have_written("laptop", 4));
    CHECK_FALSE(m.may_write("laptop"));

    f.log.set_role("laptop", Role::Editor, f.admin());
    m = f.members();
    CHECK(m.find("laptop")->role == Role::Editor);
    CHECK(m.may_have_written("laptop", 4));

    f.wrote("laptop", 5);
    f.log.remove("laptop", f.admin());
    m = f.members();
    CHECK(m.find("laptop")->removed);
    CHECK(m.find("laptop")->files_kept == 5);
    CHECK(m.may_have_written("laptop", 5));
    CHECK_FALSE(m.may_have_written("laptop", 6));
    CHECK_FALSE(m.may_write("laptop"));

    // Nothing about it counts after.
    f.log.set_role("laptop", Role::Editor, f.admin());
    m = f.members();
    CHECK(m.find("laptop")->removed);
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
        f.admit(who("server"), Role::Viewer);
        f.log.set_key_holder("server", true, f.admin());
        CHECK(f.members().find("server")->role == Role::Viewer);
        CHECK_FALSE(f.members().may_have_written("server", 1));
        f.log.set_role("server", Role::Editor, f.admin());
        m = f.members();
        CHECK(m.find("server")->role == Role::Editor);
        CHECK(m.may_have_written("server", 1));
        // Made a viewer again, it holds no admin key until given one.
        f.log.set_role("server", Role::Viewer, f.admin());
        CHECK_FALSE(f.members().find("server")->holds_admin_key);
    }
    SECTION("a viewer given the admin key, by the admin key alone")
    {
        const auto pew = who("pew");
        f.admit(pew, Role::Viewer);
        CHECK_FALSE(f.members().find("pew")->holds_admin_key);
        f.log.set_key_holder("pew", true, f.admin());
        CHECK(f.members().find("pew")->holds_admin_key);
        // It writes none of the library all the same.
        CHECK_FALSE(f.members().may_write("pew"));
        CHECK_FALSE(f.members().may_have_written("pew", 1));
        // It does admin work there, with the key; told to stop, it does no more.
        MemberLog(f.store, pew, k_library).set_size_limit(7, f.admin());
        CHECK(f.members().size_limit == 7);
        f.log.set_key_holder("pew", false, f.admin());
        CHECK_FALSE(f.members().find("pew")->holds_admin_key);
        MemberLog(f.store, pew, k_library).set_size_limit(9, f.admin());
        CHECK(f.members().size_limit == 7);
        CHECK(refused_for(f.members(), "pew", "may not"));
        f.log.set_key_holder("pew", true, SigningKey::generate());
        CHECK_FALSE(f.members().find("pew")->holds_admin_key);
        CHECK(refused_for(f.members(), "church", "admin key"));
    }
    SECTION("admin work without the admin key counts for nothing")
    {
        const auto office = who("office");
        f.admit(office);
        f.log.set_role("office", Role::Viewer, SigningKey::generate());
        m = f.members();
        CHECK(m.find("office")->role == Role::Editor);
        REQUIRE(m.refused.size() == 2);
        CHECK_THAT(m.refused[1].why, ContainsSubstring("admin key"));
    }
    SECTION("a viewer may not do admin work, even with the key")
    {
        const auto pew = who("pew");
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
    const auto laptop = who("laptop");
    const auto office = who("office");
    f.admit(laptop);
    f.admit(office);

    // The laptop has the same list, then the two work apart.
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);

    SECTION("neither having seen the other")
    {
        f.log.remove("office", f.admin());
        on_laptop.set_role("office", Role::Viewer, f.admin());
    }
    SECTION("the laptop had seen more")
    {
        f.log.remove("office", f.admin());
        on_laptop.set_size_limit(1, f.admin());
        on_laptop.set_role("office", Role::Viewer, f.admin());
    }
    SECTION("the church had seen more")
    {
        on_laptop.set_role("office", Role::Viewer, f.admin());
        f.log.set_size_limit(1, f.admin());
        f.log.remove("office", f.admin());
    }
    copy_entries(laptop_store, f.store);
    copy_entries(f.store, laptop_store);
    const auto at_church = f.members();
    const auto at_laptop = read_members(laptop_store, k_library);
    CHECK(at_church.find("office")->removed);
    CHECK(at_laptop.find("office")->removed);
    CHECK(at_church.members == at_laptop.members);
    CHECK(at_church.size_limit == at_laptop.size_limit);
}

TEST_CASE("Changing the password replaces the admin key, and the old one signs nothing after",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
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
    f.log.set_role("laptop", Role::Viewer, old_admin);
    m = f.members();
    CHECK(m.find("laptop")->role == Role::Editor);
    REQUIRE(m.refused.size() == 1);
    CHECK_THAT(m.refused[0].why, ContainsSubstring("admin key"));
    // An invite made with the old key admits nobody either.
    seventhslide::sync::Invite late{k_library, Role::Editor, k_expires, "0000000000000000", {}};
    late.founding = m.founding;
    MemberLog(f.store, who("late"), k_library).join(read_invite(seventhslide::sync::invite_code(late, old_admin)));
    CHECK(f.members().find("late") == nullptr);

    SECTION("the recovery code sets a new password, and nothing else")
    {
        const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        f.log.set_role("laptop", Role::Viewer, recovery);
        CHECK(f.members().find("laptop")->role == Role::Editor);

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
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    const auto stranger = who("stranger");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    const Gate gate(f.members());

    seventhslide::sync::ChangeFile file;
    file.library = k_library;
    file.machine = "laptop";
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

    CHECK(gate.change_file("laptop", 1, by(laptop, body)).machine == "laptop");
    CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(stranger, body)),
                      ContainsSubstring("not that computer's"));
    CHECK_THROWS_WITH(gate.change_file("laptop", 2, by(laptop, body)),
                      ContainsSubstring("not the file its name says"));
    file.machine = "stranger";
    CHECK_THROWS_AS(gate.change_file("stranger", 1, by(stranger, stamped(file, stranger))),
                    seventhslide::sync::NotYet);
    file.machine = "pew";
    CHECK_THROWS_WITH(gate.change_file("pew", 1, by(pew, stamped(file, pew))),
                      ContainsSubstring("may not change"));
    file.machine = "laptop";
    file.library = "ffffffffffffffffffffffffffffffff";
    CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(laptop, stamped(file, laptop))),
                      ContainsSubstring("another library"));
    file.library = k_library;

    SECTION("a change file without its writer's stamp")
    {
        // None, another file's, another computer's, another library's.
        auto unstamped = file;
        CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp = seventhslide::sync::stamp_file(laptop.key, k_library, "laptop", 2);
        CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp = seventhslide::sync::stamp_file(pew.key, k_library, "laptop", 1);
        CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        unstamped.stamp =
            seventhslide::sync::stamp_file(laptop.key, "ffffffffffffffffffffffffffffffff", "laptop", 1);
        CHECK_THROWS_WITH(gate.change_file("laptop", 1, by(laptop, change_file_to_json(unstamped))),
                          ContainsSubstring("its stamp is not its writer's"));
        CHECK_NOTHROW(gate.change_file("laptop", 1, by(laptop, stamped(file, laptop))));
    }

    SECTION("snapshots")
    {
        seventhslide::sync::SnapshotIndex snapshot;
        snapshot.library = k_library;
        snapshot.machine = "laptop";
        snapshot.files = {{"church", 2}};
        snapshot.stamps = {{"church", seventhslide::sync::stamp_file(f.church.key, k_library, "church", 2)}};
        CHECK(gate.snapshot({"laptop", 2}, by(laptop, snapshot_index_to_json(snapshot))).machine
              == "laptop");
        CHECK_THROWS_WITH(gate.snapshot({"laptop", 3}, by(laptop, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("not the snapshot its name says"));
        // Counting the files of a computer the list knows nothing of: not
        // yet, as its entries may be on their way.
        auto unknown = snapshot;
        unknown.files = {{"church", 2}, {"ghost", 1'000'000}};
        CHECK_THROWS_AS(gate.snapshot({"laptop", 1'000'002}, by(laptop, snapshot_index_to_json(unknown))),
                        seventhslide::sync::NotYet);
        // Each count is the word of the computer whose files it counts: not
        // past the file it stamped, nor stamped by another, nor unstamped.
        const auto refused = ContainsSubstring("did not stamp them");
        auto inflated = snapshot;
        inflated.files = {{"church", 1'000'000}};
        CHECK_THROWS_WITH(gate.snapshot({"laptop", 1'000'000}, by(laptop, snapshot_index_to_json(inflated))), refused);
        auto borrowed = snapshot;
        borrowed.stamps = {{"church", seventhslide::sync::stamp_file(laptop.key, k_library, "church", 2)}};
        CHECK_THROWS_WITH(gate.snapshot({"laptop", 2}, by(laptop, snapshot_index_to_json(borrowed))), refused);
        auto unstamped = snapshot;
        unstamped.stamps.clear();
        CHECK_THROWS_WITH(gate.snapshot({"laptop", 2}, by(laptop, snapshot_index_to_json(unstamped))), refused);
        // Of its own files, whatever its writer stamps: as it may delete them.
        auto own = snapshot;
        own.files["laptop"] = 1'000'000;
        own.stamps["laptop"] = seventhslide::sync::stamp_file(laptop.key, k_library, "laptop", 1'000'000);
        CHECK_NOTHROW(gate.snapshot({"laptop", 1'000'002}, by(laptop, snapshot_index_to_json(own))));
        // Of a computer whose joining was refused, by the key it joined with.
        const auto turned = who("turned");
        seventhslide::sync::Invite forged;
        forged.library = k_library;
        forged.expires = k_expires;
        forged.id = "0000000000000000";
        forged.founding = f.members().founding;
        MemberLog(f.store, turned, k_library)
            .join(read_invite(seventhslide::sync::invite_code(forged, SigningKey::generate())));
        const Gate later_gate(f.members());
        REQUIRE(later_gate.members().find("turned") == nullptr);
        auto of_refused = snapshot;
        of_refused.files["turned"] = 3;
        of_refused.stamps["turned"] = seventhslide::sync::stamp_file(turned.key, k_library, "turned", 3);
        CHECK_NOTHROW(later_gate.snapshot({"laptop", 5}, by(laptop, snapshot_index_to_json(of_refused))));
        of_refused.stamps["turned"] = seventhslide::sync::stamp_file(laptop.key, k_library, "turned", 3);
        CHECK_THROWS_WITH(later_gate.snapshot({"laptop", 5}, by(laptop, snapshot_index_to_json(of_refused))),
                          refused);
        snapshot.machine = "pew";
        CHECK_THROWS_WITH(gate.snapshot({"pew", 2}, by(pew, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("may not write snapshots"));
        // One of an earlier format, with no parts, is not one.
        auto earlier = snapshot_index_to_json(snapshot);
        earlier["machine"] = "laptop";
        earlier["format"] = 2;
        CHECK_THROWS_WITH(gate.snapshot({"laptop", 2}, by(laptop, earlier)), ContainsSubstring("not a snapshot in parts"));
        // One of a later format, by its label.
        auto later = earlier;
        later["format"] = seventhslide::sync::k_snapshot_format + 1;
        later.erase("records");
        CHECK(gate.snapshot({"laptop", 2}, by(laptop, later)).format == seventhslide::sync::k_snapshot_format + 1);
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
        const auto server = who("server");
        f.admit(server, Role::Viewer);
        f.log.set_key_holder("server", true, f.admin());
        const Gate after(f.members());
        file.machine = "server";
        CHECK_THROWS_AS(after.change_file("server", 1, by(server, stamped(file, server))),
                        seventhslide::sync::NotYet);
        seventhslide::sync::SnapshotIndex snapshot;
        snapshot.library = k_library;
        snapshot.machine = "server";
        snapshot.files = {{"church", 2}};
        snapshot.stamps = {{"church", seventhslide::sync::stamp_file(f.church.key, k_library, "church", 2)}};
        CHECK_THROWS_WITH(after.snapshot({"server", 2}, by(server, snapshot_index_to_json(snapshot))),
                          ContainsSubstring("may not write snapshots"));
        // Its own entry still goes: where it is, what it is called.
        MemberLog(f.store, server, k_library).set_addresses({"sync.church.example.org:7433"});
        CHECK_NOTHROW(after.member_entry("server", 2, f.store.read(Numbered::Members, "server", 2)));
    }
    SECTION("member list entries")
    {
        // The two joins pass; a founding entry does not, the library being
        // founded (the one it has is never offered again).
        CHECK_NOTHROW(gate.member_entry("laptop", 1, f.store.read(Numbered::Members, "laptop", 1)));
        CHECK_NOTHROW(gate.member_entry("pew", 1, f.store.read(Numbered::Members, "pew", 1)));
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
        CHECK_NOTHROW(gate.member_entry("pew", 1, other.read(Numbered::Members, "pew", 1)));
        // Not genuine: under another name, signed by another, from nobody known.
        CHECK_THROWS_WITH(gate.member_entry("pew", 2, other.read(Numbered::Members, "pew", 1)),
                          ContainsSubstring("not the entry its name says"));
        MemberLog(other, {"pew", "pew", SigningKey::generate()}, k_library).set_size_limit(2, f.admin());
        CHECK_THROWS_WITH(gate.member_entry("pew", 2, other.read(Numbered::Members, "pew", 2)),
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
    const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    // The founding entry as stored, by its digest.
    const auto founding = f.store.read(Numbered::Members, "church", 1);
    CHECK(invite.invite.founding == seventhslide::crypto::sha256_hex(founding));
    CHECK(f.members().founding == invite.invite.founding);

    seventhslide::test::TempDir dir;
    FolderStore laptop(dir.path / "laptop");
    MemberLog(laptop, who("laptop"), k_library).join(invite);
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
    REQUIRE(list.find("laptop") != nullptr);
    CHECK_FALSE(list.find("laptop")->removed);
    CHECK_THROWS_WITH(gate().member_entry("-", 1, forged.read(Numbered::Members, "-", 1)),
                      ContainsSubstring("founded already"));
}

TEST_CASE("A member list entry is of a size an honest one is, and a computer joins by an invite the list's admin "
          "key signed",
          "[sync][members]")
{
    Founded f;
    const auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const Gate gate(f.members());
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "other");

    // A viewer names itself, with its picture.
    const auto named = [&](const std::string& name, const std::string& image) {
        json body{{"format", seventhslide::sync::k_member_format},
                  {"library", k_library},
                  {"machine", "pew"},
                  {"sequence", 2},
                  {"seen", seen_in(f.store, "pew")},
                  {"time", "2026-01-01T00:00:00Z"},
                  {"kind", "name"},
                  {"name", name}};
        if (!image.empty()) {
            body["picture"] = {{"image", image}};
        }
        return seal(body, {{k_signed_as_computer, &pew.key}});
    };
    CHECK_NOTHROW(gate.member_entry("pew", 2, named("Pew", {})));
    CHECK_NOTHROW(gate.member_entry("pew", 2, named("Pew", std::string(seventhslide::sync::k_largest_picture, 'A'))));
    const auto too_large = ContainsSubstring("larger than any is");
    CHECK_THROWS_WITH(gate.member_entry("pew", 2, named(std::string(1024 * 1024, 'a'), {})), too_large);
    CHECK_THROWS_WITH(gate.member_entry("pew", 2, named("Pew", std::string(seventhslide::sync::k_largest_name_entry, 'A'))),
                      too_large);
    CHECK_THROWS_WITH(gate.member_entry("pew", 2, named(std::string(seventhslide::sync::k_longest_computer_name + 1, 'a'), {})),
                      ContainsSubstring("no name a computer may go by"));
    // Any other entry has room for what an honest one says, and no more.
    write_entry(other, pew, 2, seen_in(f.store, "pew"), "addresses",
                {{"addresses", json::array()}, {"pad", std::string(seventhslide::sync::k_largest_member_entry, 'a')}}, {});
    CHECK_THROWS_WITH(gate.member_entry("pew", 2, other.read(Numbered::Members, "pew", 2)), too_large);
    // Nor is one written here that no other computer would take.
    CHECK_THROWS(MemberLog(f.store, pew, k_library)
                     .rename("Pew", {{}, {}, std::string(seventhslide::sync::k_largest_name_entry, 'A')}));

    // Joining under a new machine id: by an invite the list's admin key
    // signed, that the entry proves it holds.
    MemberLog(other, who("good"), k_library).join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin())));
    CHECK_NOTHROW(gate.member_entry("good", 1, other.read(Numbered::Members, "good", 1)));
    // By one no admin key of the list's signed: not yet, as a password
    // changed may be on its way.
    seventhslide::sync::Invite forged;
    forged.library = k_library;
    forged.expires = k_expires;
    forged.id = "0000000000000000";
    forged.founding = f.members().founding;
    MemberLog(other, who("forger"), k_library)
        .join(read_invite(seventhslide::sync::invite_code(forged, SigningKey::generate())));
    CHECK_THROWS_AS(gate.member_entry("forger", 1, other.read(Numbered::Members, "forger", 1)),
                    seventhslide::sync::NotYet);
    // Without proof of holding it, or an invite at all: refused.
    const auto cheat = who("cheat");
    const auto real = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    const auto one_time = SigningKey::generate();
    const json computer{{"machine", "cheat"}, {"key", cheat.key.public_key().base64()}};
    write_entry(other, cheat, 1, json::object(), "join", {{"computer", computer}, {"invite", real.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &one_time}});
    CHECK_THROWS_WITH(gate.member_entry("cheat", 1, other.read(Numbered::Members, "cheat", 1)),
                      ContainsSubstring("does not prove it holds an invite"));
    write_entry(other, again_as(cheat, "cheat-2"), 1, json::object(), "join",
                {{"computer", computer}, {"invite", "none"}}, {});
    CHECK_THROWS_WITH(gate.member_entry("cheat-2", 1, other.read(Numbered::Members, "cheat-2", 1)),
                      ContainsSubstring("could not be read"));
    // Moving from a machine id that is not its computer's: not yet.
    const auto mover = who("mover");
    write_entry(other, mover, 1, json::object(), "move",
                {{"computer", {{"machine", "mover"}, {"key", mover.key.public_key().base64()}}},
                 {"from", "pew"},
                 {"files_kept", 0}},
                {});
    CHECK_THROWS_AS(gate.member_entry("mover", 1, other.read(Numbered::Members, "mover", 1)),
                    seventhslide::sync::NotYet);
    write_entry(other, again_as(pew, "pew-2"), 1, json::object(), "move",
                {{"computer", {{"machine", "pew-2"}, {"key", pew.key.public_key().base64()}}},
                 {"from", "pew"},
                 {"files_kept", 0}},
                {});
    CHECK_NOTHROW(gate.member_entry("pew-2", 1, other.read(Numbered::Members, "pew-2", 1)));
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
    const auto laptop = who("laptop");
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
        write_entry(store, f.church, church_n, {{"laptop", laptop_n}}, "name",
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
    CHECK(m.find("laptop")->name == "Laptop " + std::to_string(k_turns - 1));
    CHECK(m.heads.at("church") == church_n);
    CHECK(m.heads.at("laptop") == laptop_n);
    CHECK(store.member_reads == entries);
    // One more comes: only it is read, and the list resolved again from
    // what was read already.
    write_entry(store, laptop, laptop_n + 1, {{"church", church_n}}, "name", {{"name", "Laptop"}}, {});
    const auto again = read_members(store, k_library);
    CHECK(again.find("laptop")->name == "Laptop");
    CHECK(again.heads.at("laptop") == laptop_n + 1);
    CHECK(store.member_reads == entries + 1);
}

namespace {

/// The id of one of many computers: ``n``, longer than most and in its order.
std::string numbered_machine(unsigned n)
{
    char machine[33];
    std::snprintf(machine, sizeof machine, "%032x", n);
    return machine;
}

}  // namespace

TEST_CASE("Thousands of moves, each having seen all before it, are placed in one read", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        for (const auto n : f.store.sequences(Numbered::Members, machine)) {
            store.write(Numbered::Members, machine, n, f.store.read(Numbered::Members, machine, n));
        }
    }
    constexpr unsigned k_moves = 5000;
    std::string last = "laptop";
    for (unsigned n = 0; n < k_moves; ++n) {
        const auto next = again_as(laptop, numbered_machine(n));
        write_entry(store, next, 1, {{last, 1}}, "move",
                    {{"computer", {{"machine", next.machine}, {"key", next.key.public_key().base64()}}},
                     {"from", last},
                     {"files_kept", 0}},
                    {});
        last = next.machine;
    }
    const auto m = read_members(store, k_library);
    CHECK(m.refused.empty());
    CHECK(m.waiting.empty());
    CHECK(m.members.size() == k_moves + 2);
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(last)});
}

TEST_CASE("No file nested deeper than any is let in: an entry, a change file, a snapshot's part", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto pew = who("pew");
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
                    {"machine", "pew"},
                    {"sequence", 2},
                    {"seen", seen_in(f.store, "")},
                    {"time", "2026-01-01T00:00:00Z"},
                    {"kind", "name"},
                    {"name", "Pew"}};
    CHECK_NOTHROW(gate.member_entry("pew", 2, sealed(name.dump(), pew.key)));
    CHECK_THROWS_WITH(gate.member_entry("pew", 2, sealed(padded(name), pew.key)), ContainsSubstring("nested too deep"));

    seventhslide::sync::ChangeFile file;
    file.library = k_library;
    file.machine = "laptop";
    file.sequence = 1;
    file.stamp = seventhslide::sync::stamp_file(laptop.key, k_library, "laptop", 1);
    const auto change = seventhslide::sync::change_file_to_json(file);
    CHECK(gate.change_file("laptop", 1, sealed(change.dump(), laptop.key)).machine == "laptop");
    CHECK_THROWS_WITH(gate.change_file("laptop", 1, sealed(padded(change), laptop.key)),
                      ContainsSubstring("nested too deep"));

    const auto part = padded(json{{"format", 4}, {"records", json::array()}, {"held", json::array()}, {"media", json::array()}});
    CHECK_THROWS_WITH(Gate::snapshot_part(seventhslide::crypto::sha256_hex(part), part),
                      ContainsSubstring("nested too deep"));
}

TEST_CASE("A signage machine joins holding nothing, and is one for good", "[sync][members][signage]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto sign = who("sign");
    f.admit(laptop);
    f.admit(sign, Role::Signage);
    MemberLog own(f.store, sign, k_library);

    // Joined: no change file of its own counts, and no admin key.
    const auto first = f.members();
    const auto* joined = first.find("sign");
    REQUIRE(joined != nullptr);
    INFO(describe(first));
    CHECK(joined->role == Role::Signage);
    CHECK(joined->files_kept == 0);
    CHECK_FALSE(joined->has_edited);
    CHECK_FALSE(joined->has_admin_key());
    CHECK_FALSE(f.members().holds_library("sign"));
    CHECK_FALSE(f.members().may_write("sign"));
    CHECK(f.members().holds_library("laptop"));

    // It names itself, and says where it takes connections, as any member;
    // an invite never names it as a way in, holding nothing to let one in to.
    own.rename("Lobby screen");
    own.set_addresses({"10.0.0.9:7433"});
    MemberLog(f.store, laptop, k_library).set_addresses({"10.0.0.8:7433"});
    CHECK(f.members().find("sign")->name == "Lobby screen");
    const auto through = read_invite(f.log.invite(Role::Editor, k_expires, f.admin())).invite.through;
    CHECK(std::ranges::none_of(through, [](const auto& c) { return c.machine == "sign"; }));
    CHECK(std::ranges::any_of(through, [](const auto& c) { return c.machine == "laptop"; }));

    // No role change to or from a signage machine: refused here, and on the
    // list when written all the same.
    CHECK_THROWS_AS(f.log.set_role("sign", Role::Editor, f.admin()), std::invalid_argument);
    CHECK_THROWS_AS(f.log.set_role("laptop", Role::Signage, f.admin()), std::invalid_argument);
    CHECK_THROWS_AS(f.log.set_key_holder("sign", true, f.admin()), std::invalid_argument);
    const auto by_hand = [&](const std::string& kind, json fields) {
        const auto next = static_cast<std::int64_t>(f.store.sequences(Numbered::Members, "church").size()) + 1;
        write_entry(f.store, f.church, next, seen_in(f.store, "church"), kind, std::move(fields),
                    {{k_signed_as_admin, &f.admin()}});
    };
    by_hand("role", {{"target", "sign"}, {"role", "editor"}});
    by_hand("role", {{"target", "laptop"}, {"role", "signage"}, {"files_kept", 0}});
    by_hand("holds_key", {{"target", "sign"}, {"holds", true}});
    const auto after = f.members();
    INFO(describe(after));
    CHECK(after.find("sign")->role == Role::Signage);
    CHECK(after.find("laptop")->role == Role::Editor);
    CHECK_FALSE(after.find("sign")->has_admin_key());
    CHECK(refused_for(after, "church", "a signage machine is one for good"));
    CHECK(refused_for(after, "church", "holds no admin key"));

    // Nor does it do admin work, whatever signs the entry.
    own.set_size_limit(1000, f.admin());
    const auto limited = f.members();
    CHECK(limited.size_limit == 0);
    CHECK(refused_for(limited, "sign", "may not"));
}

TEST_CASE("The gate refuses a signage machine's files, whoever built on them", "[sync][members][signage]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto sign = who("sign");
    f.admit(laptop);
    f.admit(sign, Role::Signage);
    const auto by = [&](const Identity& id, const json& j) { return seal(j, {{k_signed_as_computer, &id.key}}); };

    // The laptop's change file says it was made on top of the machine's: no
    // matter, the machine's is never one.
    seventhslide::sync::ChangeFile laptops;
    laptops.library = k_library;
    laptops.machine = "laptop";
    laptops.sequence = 1;
    laptops.seen = {{"sign", 1}};
    f.store.write(Numbered::Changes, "laptop", 1, by(laptop, change_file_to_json(laptops)));
    seventhslide::sync::Vouches vouches(f.store);
    vouches.refresh();
    REQUIRE(vouches.up_to("sign", f.members()) == 1);
    const Gate gate(f.members(), &vouches);
    CHECK_FALSE(gate.may_count("sign", 1));

    seventhslide::sync::ChangeFile signs;
    signs.library = k_library;
    signs.machine = "sign";
    signs.sequence = 1;
    CHECK_THROWS_WITH(gate.change_file("sign", 1, by(sign, change_file_to_json(signs))),
                      ContainsSubstring("signage machine"));

    seventhslide::sync::SnapshotIndex snapshot;
    snapshot.library = k_library;
    snapshot.machine = "sign";
    snapshot.files = {{"church", 2}};
    CHECK_THROWS_WITH(gate.snapshot({"sign", 2}, by(sign, snapshot_index_to_json(snapshot))),
                      ContainsSubstring("may not write snapshots"));
    // Its own entries go, as any member's.
    CHECK_NOTHROW(gate.member_entry("sign", 1, f.store.read(Numbered::Members, "sign", 1)));
}

TEST_CASE("The gate takes a change file from the member that wrote it", "[sync][members][file]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    const auto sign = who("sign");
    const auto stranger = who("stranger");
    f.admit(laptop);
    f.admit(pew, Role::Viewer);
    f.admit(sign, Role::Signage);
    const Gate gate(f.members());
    const seventhslide::sync::FileId first{"laptop", 1};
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
    CHECK_THROWS_AS(gate.changes({"laptop", 2}, text), seventhslide::sync::DamagedFile);
    CHECK_THROWS_AS(gate.changes(first, written(first, laptop, std::string(32, 'f'))),
                    seventhslide::sync::DamagedFile);
    // As its writer made it, and no file of a library.
    CHECK_THROWS_AS(gate.changes(first, seventhslide::sync::sign_file(name, "{}", laptop.key)),
                    seventhslide::sync::RefusedFile);

    CHECK_THROWS_AS(gate.changes({"stranger", 1}, written({"stranger", 1}, stranger)), seventhslide::sync::NotYet);
    CHECK_THROWS_WITH(gate.changes({"sign", 1}, written({"sign", 1}, sign)), ContainsSubstring("signage machine"));
    // Whether a viewer's counts is asked apart.
    CHECK_NOTHROW(gate.changes({"pew", 1}, written({"pew", 1}, pew)));
    CHECK_THROWS_AS(gate.admit_change_file("pew", 1), seventhslide::sync::NotYet);
}

TEST_CASE("The gate takes a snapshot of what each computer signed, and says whether it may be joined now",
          "[sync][members][snapshot]")
{
    namespace sync = seventhslide::sync;
    Founded f;
    const auto laptop = who("laptop");
    const auto pew = who("pew");
    const auto stranger = who("stranger");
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
    f.log.set_role("laptop", Role::Viewer, f.admin());
    CHECK_FALSE(Gate(f.members()).may_join(label));
}

TEST_CASE("An entry naming a role this SeventhSlide does not know is refused alone", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    // An earlier SeventhSlide, met with a later role: the role change and the
    // invite naming it are refused, and the entries after them count.
    for (const auto& [kind, fields] :
         {std::pair<std::string, json>{"role", {{"target", "laptop"}, {"role", "projectionist"}}},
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
    CHECK(list.find("laptop")->role == Role::Editor);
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
    const auto laptop = who("laptop");
    const auto office = who("office");
    f.admit(laptop);
    f.admit(office);
    const auto old_admin = f.admin();

    f.log.replace_admin("roses of sharon", f.admin(), k_quick);
    const auto new_admin_key = *f.members().admin;

    // The laptop, holding the old key, writes as if it had not seen the
    // change: it claims to have seen only the founding and the office's join.
    write_entry(f.store, laptop, 2, {{"church", 1}, {"office", 1}}, "role",
                {{"target", "office"}, {"role", "viewer"}, {"files_kept", 0}},
                {{k_signed_as_admin, &old_admin}});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(*m.admin == new_admin_key);
    CHECK(m.find("office")->role == Role::Editor);
    CHECK(refused_for(m, "laptop", "admin key replaced meanwhile"));
}

TEST_CASE("A removed computer's entries made apart from its removal do not count",
          "[sync][members]")
{
    Founded f;
    // "abel" sorts before "church": where two password changes tie, its
    // would win.
    const auto abel = who("abel");
    f.admit(abel);
    const auto old_admin = f.admin();
    const auto apart = seen_in(f.store, "abel");

    // The church removes abel, then changes the password.
    f.log.remove("abel", f.admin());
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
    CHECK(m.find("abel")->removed);
    CHECK(*m.admin == changed.admin.public_key());
    CHECK(m.size_limit == 0);
    CHECK(refused_for(m, "abel", "removal"));
    CHECK(f.log.unlock_admin("roses of sharon") == changed.admin);
}

TEST_CASE("The recovery code wins over a password change made apart from it", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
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
        CHECK(refused_for(m, "laptop", "admin key replaced meanwhile"));
    }
}

TEST_CASE("What an invite leaves on the list gets nobody else in", "[sync][members]")
{
    Founded f;
    const auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    MemberLog(f.store, who("laptop"), k_library).join(read_invite(code));
    const auto invite_on_the_list = [&] {
        return unseal(f.store.read(Numbered::Members, "laptop", 1), "entry").body.at("invite").get<std::string>();
    };
    // A computer that has seen nothing since the invite was made, as a viewer
    // with the list could pretend to be.
    const auto first_entries = [&](const Identity&) {
        return json{{"church", read_invite(code).invite.seen.at("church")}};
    };

    SECTION("the secret is not on the list")
    {
        CHECK(f.store.read(Numbered::Members, "laptop", 1).find(seventhslide::crypto::to_base64(read_invite(code).secret->seed()))
              == std::string::npos);
        CHECK_FALSE(read_invite(invite_on_the_list()).secret.has_value());
        // MemberLog will not write a join without it.
        MemberLog thief(f.store, who("thief"), k_library);
        CHECK_THROWS_WITH(thief.join(read_invite(invite_on_the_list())), ContainsSubstring("Ask for a new one"));
    }
    SECTION("a join on it, unproved, is refused")
    {
        const auto thief = who("thief");
        write_entry(f.store, thief, 1, first_entries(thief), "join",
                    {{"computer", {{"machine", "thief"}, {"key", thief.key.public_key().base64()}}},
                     {"invite", invite_on_the_list()}},
                    {});
        const auto m = f.members();
        CHECK(m.find("thief") == nullptr);
        CHECK(refused_for(m, "thief", "does not prove"));
    }
    SECTION("a proof by another key is no proof")
    {
        const auto thief = who("thief");
        const auto other = SigningKey::generate();
        write_entry(f.store, thief, 1, first_entries(thief), "join",
                    {{"computer", {{"machine", "thief"}, {"key", thief.key.public_key().base64()}}},
                     {"invite", invite_on_the_list()}},
                    {{seventhslide::sync::k_signed_as_invite, &other}});
        CHECK(f.members().find("thief") == nullptr);
        CHECK(refused_for(f.members(), "thief", "does not prove"));
    }
    SECTION("the laptop's entry proves the invite for the laptop only")
    {
        const auto entry = f.store.read(Numbered::Members, "laptop", 1);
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

    const auto laptop = who("laptop");
    const auto one_time = SigningKey::generate();
    write_entry(f.store, laptop, 1, {{"church", 1}}, "join",
                {{"computer", {{"machine", "laptop"}, {"key", laptop.key.public_key().base64()}}},
                 {"invite", sealed}},
                {{seventhslide::sync::k_signed_as_invite, &one_time}});
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find("laptop") == nullptr);
    CHECK(refused_for(m, "laptop", "no proof"));
    // Still, it joined rather than founded the library.
    const auto read = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(read.now() != nullptr);
    CHECK(seventhslide::sync::joined_here(*read.now(), "laptop"));
    CHECK_FALSE(seventhslide::sync::joined_here(*read.now(), "church"));
    const auto other = seventhslide::sync::member_list(f.store, "ffffffffffffffffffffffffffffffff");
    REQUIRE(other.now() != nullptr);
    CHECK_FALSE(seventhslide::sync::joined_here(*other.now(), "laptop"));
    CHECK_FALSE(seventhslide::sync::proved_invite(f.store.read(Numbered::Members, "laptop", 1), k_library,
                                                  laptop.key.public_key())
                    .has_value());
}

TEST_CASE("The list says which invites were used, and who has been an editor", "[sync][members]")
{
    Founded f;
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    const auto unused = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, who("laptop"), k_library).join(read_invite(code));
    f.admit(who("pew"), Role::Viewer);
    auto m = f.members();
    CHECK(m.invites_used.contains(read_invite(code).invite.id));
    CHECK_FALSE(m.invites_used.contains(unused.invite.id));

    CHECK(m.find("church")->has_edited);
    CHECK(m.find("laptop")->has_edited);
    CHECK_FALSE(m.find("pew")->has_edited);
    // A viewer made so keeps having been one; one made an editor has now.
    f.log.set_role("laptop", Role::Viewer, f.admin());
    CHECK(f.members().find("laptop")->has_edited);
    f.log.set_role("pew", Role::Editor, f.admin());
    f.log.set_role("pew", Role::Viewer, f.admin());
    CHECK(f.members().find("pew")->has_edited);
}

TEST_CASE("The list says each invite made, until it is used or withdrawn", "[sync][members]")
{
    Founded f;
    const auto viewer = read_invite(f.log.invite(Role::Viewer, k_expires, f.admin()));
    const auto editor = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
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

    MemberLog(f.store, who("pew"), k_library).join(viewer);
    m = f.members();
    CHECK_FALSE(m.invites.contains(viewer.invite.id));
    CHECK(m.invites.contains(editor.invite.id));

    f.log.withdraw_invite(editor.invite.id, f.admin());
    m = f.members();
    CHECK_FALSE(m.invites.contains(editor.invite.id));
    CHECK(m.invites_withdrawn.contains(editor.invite.id));

    // A withdrawn invite admits nobody.
    MemberLog(f.store, who("late"), k_library).join(editor);
    m = f.members();
    CHECK(m.find("late") == nullptr);
    CHECK(refused_for(m, "late", "withdrawn"));
    CHECK(m.find("pew") != nullptr);
}

TEST_CASE("A new admin key ends the invites made before it", "[sync][members]")
{
    Founded f;
    const auto before = read_invite(f.log.invite(Role::Viewer, k_expires, f.admin()));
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
        MemberLog(f.store, who("late"), k_library).join(before);
        CHECK(f.members().find("late") == nullptr);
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
    const auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);
    const auto pew = who("pew");

    SECTION("a join made apart from the withdrawal does not count")
    {
        // The pew joins at the church, which makes it a viewer; the laptop,
        // apart, withdraws the invite.
        MemberLog(f.store, pew, k_library).join(code);
        f.log.set_role("pew", Role::Viewer, f.admin());
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        copy_entries(f.store, laptop_store);
        const auto at_church = f.members();
        const auto at_laptop = read_members(laptop_store, k_library);
        INFO(describe(at_church));
        for (const auto* m : {&at_church, &at_laptop}) {
            CHECK(m->find("pew") == nullptr);
            CHECK(refused_for(*m, "pew", "its invite was withdrawn"));
            CHECK(refused_for(*m, "church", "not a member"));
            CHECK(m->invites_withdrawn.contains(code.invite.id));
        }
        CHECK(at_church.members == at_laptop.members);
    }
    SECTION("a join the withdrawal had seen stands")
    {
        MemberLog(f.store, pew, k_library).join(code);
        copy_entries(f.store, laptop_store);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find("pew") != nullptr);
        CHECK(m.refused.empty());
    }
    SECTION("a withdrawal made with a password changed meanwhile does not count")
    {
        MemberLog(f.store, pew, k_library).join(code);
        f.log.replace_admin("roses of sharon", f.admin(), k_quick);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find("pew") != nullptr);
        CHECK(refused_for(m, "laptop", "admin key replaced meanwhile"));
        CHECK_FALSE(m.invites_withdrawn.contains(code.invite.id));
    }
}

TEST_CASE("Two computers agree on the list once each has the other's entries, those of a computer whose join does "
          "not count too",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto stage = who("stage");
    f.admit(laptop);
    f.admit(stage);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    seventhslide::test::TempDir dir;
    FolderStore laptop_store(dir.path / "sync");
    copy_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);
    const auto server = who("server");
    MemberLog on_server(laptop_store, server, k_library);
    bool removed = false;
    bool let_in = false;
    std::string behind;

    // Apart: a computer joins at the laptop, which goes on from there, and the
    // church ends what let it in.
    SECTION("its invite withdrawn, once it had said where it takes connections")
    {
        on_server.join(code);
        on_server.set_addresses({"192.168.1.20:8766"});
        on_laptop.remove("stage", f.admin());
        f.log.withdraw_invite(code.invite.id, f.admin());
        removed = true;
    }
    SECTION("the password changed")
    {
        on_server.join(code);
        on_server.set_addresses({"192.168.1.20:8766"});
        f.log.replace_admin("roses of sharon", f.admin(), k_quick);
    }
    SECTION("its invite withdrawn, once it had moved to another machine id")
    {
        on_server.join(code);
        const auto moved = again_as(server, "server-2");
        MemberLog(laptop_store, moved, k_library).move("server", 0);
        MemberLog(laptop_store, moved, k_library).set_addresses({"192.168.1.20:8766"});
        on_laptop.remove("stage", f.admin());
        f.log.withdraw_invite(code.invite.id, f.admin());
        removed = true;
    }
    SECTION("its invite made under a new password that another by the recovery code cancels")
    {
        const auto changed = on_laptop.replace_admin("roses of sharon", f.admin(), k_quick);
        on_server.join(read_invite(on_laptop.invite(Role::Editor, k_expires, changed.admin)));
        on_server.set_addresses({"192.168.1.20:8766"});
        const auto recovery = seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        REQUIRE(recovery.has_value());
        f.log.replace_admin("hyssop and myrrh", *recovery, k_quick);
    }
    SECTION("its library copied, and moved on by each copy")
    {
        MemberLog(f.store, server, k_library).join(code);
        copy_entries(f.store, laptop_store);
        let_in = true;
        // Placed first at the church, and at the laptop.
        const auto [at_church, at_laptop] = GENERATE(std::pair("a-1", "b-2"), std::pair("b-1", "a-2"));
        behind = std::max<std::string>(at_church, at_laptop);
        for (const auto& [store, id] : {std::pair(&f.store, at_church), std::pair(&laptop_store, at_laptop)}) {
            const auto moved = again_as(server, id);
            MemberLog(*store, moved, k_library).move("server", 0);
            MemberLog(*store, moved, k_library).set_addresses({"192.168.1.20:8766"});
        }
    }
    SECTION("moved on, and joined again by an invite that had not seen it move")
    {
        MemberLog(f.store, server, k_library).join(code);
        copy_entries(f.store, laptop_store);
        let_in = true;
        behind = "server-2";
        // The move is placed after the join.
        for (int i = 0; i < 8; ++i) {
            on_server.rename("Server");
        }
        const auto moved = again_as(server, "server-2");
        MemberLog(laptop_store, moved, k_library).move("server", 0);
        MemberLog(laptop_store, moved, k_library).set_addresses({"192.168.1.20:8766"});
        const auto again = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
        MemberLog(f.store, again_as(server, "server-3"), k_library).join(again);
    }
    on_laptop.rename("Ada's laptop");

    take_entries(laptop_store, f.store);
    take_entries(f.store, laptop_store);
    const auto at_church = f.members();
    const auto at_laptop = read_members(laptop_store, k_library);
    INFO(describe(at_church));
    CHECK((at_church.find("server") != nullptr) == let_in);
    CHECK((!let_in || at_church.find("server")->removed));
    CHECK((behind.empty() || refused_for(at_church, behind, "had left")));
    CHECK(at_church.find("laptop")->name == "Ada's laptop");
    CHECK(at_church.find("stage")->removed == removed);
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
    const auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    const auto second = f.log.invite(Role::Editor, k_expires, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    copy_entries(f.store, elsewhere);
    const auto server = who("server");
    MemberLog(elsewhere, server, k_library).join(code);
    f.log.withdraw_invite(code.invite.id, f.admin());
    copy_entries(elsewhere, f.store);

    // Another computer joins by an invite of its own as number 2 of the
    // server's.
    const Identity stranger{"server", "Stranger", SigningKey::generate()};
    const auto invite = read_invite(second);
    REQUIRE(invite.secret.has_value());
    const json computer{{"machine", "server"}, {"key", stranger.key.public_key().base64()}, {"name", "Stranger"}};
    write_entry(f.store, stranger, 2, json{{"church", 1}}, "join",
                json{{"computer", computer}, {"invite", invite.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    const auto theirs = f.store.read(Numbered::Members, "server", 2);
    CHECK_THROWS_WITH(Gate(read_members(elsewhere, k_library)).member_entry("server", 2, theirs),
                      ContainsSubstring("not that computer's"));
    // Nor is it taken where the server's first entry is not here yet.
    seventhslide::test::TempDir other;
    FolderStore without(other.path / "sync");
    for (const auto n : f.store.sequences(Numbered::Members, "church")) {
        without.write(Numbered::Members, "church", n, f.store.read(Numbered::Members, "church", n));
    }
    CHECK_THROWS_AS(Gate(read_members(without, k_library)).member_entry("server", 2, theirs),
                    seventhslide::sync::NotYet);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find("server") == nullptr);
    REQUIRE(m.key_of("server") != nullptr);
    CHECK(*m.key_of("server") == server.key.public_key());
    // So the server's own next entry is taken, and no other's.
    write_entry(elsewhere, server, 3, json::object(), "name", json{{"name", "Server"}}, {});
    const auto own = elsewhere.read(Numbered::Members, "server", 3);
    CHECK_NOTHROW(Gate(m).member_entry("server", 3, own));
    write_entry(f.store, stranger, 3, json::object(), "name", json{{"name", "Mine"}}, {});
    const auto not_own = f.store.read(Numbered::Members, "server", 3);
    CHECK_THROWS_WITH(Gate(m).member_entry("server", 3, not_own), ContainsSubstring("not that computer's"));
}

TEST_CASE("Only a computer holding the admin key says an invite was made or withdrawn",
          "[sync][members]")
{
    Founded f;
    const auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    const auto next = static_cast<std::int64_t>(f.store.sequences(Numbered::Members, "pew").size()) + 1;
    // Signed by the pew alone: no admin key.
    write_entry(f.store, pew, next, seen_in(f.store, "pew"), "withdraw", {{"invite", code.invite.id}}, {});
    write_entry(f.store, pew, next + 1, seen_in(f.store, "pew"), "invite",
                {{"invite", "feedfacefeedface"}, {"role", "editor"}, {"expires", k_expires}}, {});
    const auto m = f.members();
    CHECK(m.invites.contains(code.invite.id));
    CHECK_FALSE(m.invites.contains("feedfacefeedface"));
    CHECK(m.invites_withdrawn.empty());
    CHECK(refused_for(m, "pew", "may not"));
}

TEST_CASE("An invite admits one computer, or two that used it apart", "[sync][members]")
{
    Founded f;
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    MemberLog(f.store, who("first"), k_library).join(read_invite(code));

    SECTION("used again by a computer that had seen it used")
    {
        MemberLog(f.store, who("second"), k_library).join(read_invite(code));
        const auto m = f.members();
        CHECK(m.find("first") != nullptr);
        CHECK(m.find("second") == nullptr);
        CHECK(refused_for(m, "second", "used already"));
    }
    SECTION("used by two computers apart: both are in, for the password to remove one")
    {
        seventhslide::test::TempDir dir;
        FolderStore apart(dir.path / "sync");
        for (const auto n : f.store.sequences(Numbered::Members, "church")) {
            apart.write(Numbered::Members, "church", n, f.store.read(Numbered::Members, "church", n));
        }
        MemberLog(apart, who("second"), k_library).join(read_invite(code));
        copy_entries(apart, f.store);
        const auto m = f.members();
        CHECK(m.find("first") != nullptr);
        CHECK(m.find("second") != nullptr);
        CHECK(m.refused.empty());
    }
}

TEST_CASE("A copy of a used invite code joins beside its first computer, until a password change made apart from "
          "it cancels it",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, laptop, k_library).join(invite);
    // Whoever kept a copy of the laptop's code writes a join under an id of
    // its own, saying it saw only what the invite saw.
    const Identity copy{"-", "copy", SigningKey::generate()};
    const auto join_by_copy = [&] {
        write_entry(f.store, copy, 1, json(invite.invite.seen), "join",
                    {{"computer", {{"machine", "-"}, {"key", copy.key.public_key().base64()}}},
                     {"invite", invite.sealed}},
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    };
    SECTION("made apart from the first use: on the list beside it, for an admin to remove")
    {
        join_by_copy();
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find("laptop") != nullptr);
        CHECK(m.find("-") != nullptr);
        check_everywhere(f.store);
    }
    SECTION("made apart from a password change: cancelled; the join the change saw stands")
    {
        const auto changed = f.log.replace_admin("cedars of lebanon", f.admin(), k_quick);
        join_by_copy();
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find("-") == nullptr);
        CHECK(refused_for(m, "-", "admin key replaced meanwhile"));
        REQUIRE(m.find("laptop") != nullptr);
        CHECK_FALSE(m.find("laptop")->removed);
        CHECK(*m.admin == changed.admin.public_key());
        check_everywhere(f.store);
    }
}

TEST_CASE("Joins written in numbers on an invite whose use they saw let no one in, and make no later entry larger",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, laptop, k_library).join(invite);
    REQUIRE(f.members().find("laptop") != nullptr);
    // The laptop's code, kept: a join under each of many new ids, each a
    // computer of its own, each having seen the laptop's.
    const auto seen = seen_in(f.store, "");
    for (unsigned n = 0; n < 400; ++n) {
        const auto junk = who(numbered_machine(n));
        write_entry(f.store, junk, 1, seen, "join",
                    {{"computer", {{"machine", junk.machine}, {"key", junk.key.public_key().base64()}}},
                     {"invite", invite.sealed}},
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
        CHECK_NOTHROW(Gate(f.members()).member_entry(junk.machine, 1, f.store.read(Numbered::Members, junk.machine, 1)));
    }
    const auto m = f.members();
    INFO(describe(m).substr(0, 2000));
    CHECK(m.members.size() == 2);
    CHECK(m.find("laptop") != nullptr);
    CHECK(m.refused.size() == 400);
    CHECK(m.heads.size() == 2);
    // The admin's work goes on: its entries name the two computers alone.
    f.log.remove("laptop", f.admin());
    CHECK(f.store.read(Numbered::Members, "church", f.store.sequences(Numbered::Members, "church").back()).size()
          < 2048);
    CHECK(f.members().find("laptop")->removed);
}

TEST_CASE("A computer joining again under a new machine id leaves the one it was on the list under",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 3);
    MemberLog(f.store, laptop, k_library).rename("Laptop");
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());

    // Its library deleted, it joins again with none of it here.
    seventhslide::test::TempDir dir;
    FolderStore fresh(dir.path / "sync");
    const auto again = again_as(laptop, "laptop-2");
    MemberLog(fresh, again, k_library).join(read_invite(code));
    CHECK(fresh.sequences(Numbered::Members, "laptop-2") == std::vector<std::int64_t>{1});
    copy_entries(fresh, f.store);
    copy_entries(f.store, fresh);
    for (auto* store : {&f.store, &fresh}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.waiting.empty());
        CHECK(m.find("laptop")->removed);
        CHECK(m.find("laptop")->name == "Laptop");
        // What it wrote there counts as it did.
        CHECK(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_write("laptop"));
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find("laptop-2")});
        CHECK(m.may_write("laptop-2"));
        CHECK(m.invites_used.contains(read_invite(code).invite.id));
    }
    // What it writes now goes under the new id, and counts everywhere.
    MemberLog(fresh, again, k_library).rename("Laptop again");
    copy_entries(fresh, f.store);
    CHECK(f.members().find("laptop-2")->name == "Laptop again");
    check_everywhere(f.store);
    // The id it left is never on the list again.
    MemberLog(f.store, laptop, k_library).join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin())));
    CHECK(f.members().find("laptop")->removed);
    CHECK(refused_for(f.members(), "laptop", "a machine id joins once"));
}

TEST_CASE("What a computer wrote under the id it left counts, but what it wrote there after joining again",
          "[sync][members]")
{
    // Of two entries neither had seen, the lower machine id's is placed first.
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto laptop = who("laptop");
        f.admit(laptop);
        const auto apart = seen_in(f.store, "laptop");
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        seventhslide::test::TempDir dir;
        FolderStore fresh(dir.path / "sync");
        MemberLog(fresh, again_as(laptop, machine), k_library).join(read_invite(code));
        // Written before it joined again, and not seen by the invite: by its
        // writer's lights, it was on the list.
        write_entry(f.store, laptop, 2, apart, "name", {{"name", "Before"}}, {});
        copy_entries(fresh, f.store);
        auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find("laptop")->removed);
        CHECK(m.find("laptop")->name == "Before");
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(machine)});
        // Written having seen its join again: refused.
        write_entry(f.store, laptop, 3, seen_in(f.store, "laptop"), "name", {{"name", "After"}}, {});
        m = f.members();
        CHECK(m.find("laptop")->name == "Before");
        CHECK(refused_for(m, "laptop", "had been removed"));
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check("aa-laptop");
    }
    SECTION("the entry placed first")
    {
        check("zz-laptop");
    }
}

TEST_CASE("A computer that left joins again by any new invite, under a new machine id", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 3);
    const auto made_before = f.log.invite(Role::Viewer, k_expires, f.admin());
    MemberLog(f.store, laptop, k_library).leave();
    REQUIRE(f.members().find("laptop")->removed);

    MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).join(read_invite(made_before));
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find("laptop")->removed);
    CHECK(m.find("laptop")->files_kept == 3);
    REQUIRE(m.on_list(laptop.key.public_key()) == std::vector{m.find("laptop-2")});
    CHECK(m.find("laptop-2")->role == Role::Viewer);
    check_everywhere(f.store);
}

TEST_CASE("A computer removed joins again by any invite it holds, under a new machine id", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    const auto apart = seen_in(f.store, "laptop");
    const auto made_before = f.log.invite(Role::Editor, k_expires, f.admin());
    f.log.remove("laptop", f.admin());
    REQUIRE(f.members().find("laptop")->removed);
    const auto& key = laptop.key.public_key();

    SECTION("an invite made before its removal, as any other: withdrawing it keeps it out")
    {
        MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).join(read_invite(made_before));
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find("laptop")->removed);
        CHECK(m.on_list(key) == std::vector{m.find("laptop-2")});
        check_everywhere(f.store);
    }
    SECTION("what it wrote apart from its removal does not count")
    {
        write_entry(f.store, laptop, 2, apart, "name", {{"name", "Written apart"}}, {});
        const auto m = f.members();
        CHECK(m.find("laptop")->name == "laptop");
        CHECK(refused_for(m, "laptop", "apart from its computer's removal"));
    }
    SECTION("under its old machine id, or another computer under it: refused")
    {
        MemberLog(f.store, laptop, k_library).join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin())));
        f.admit({"laptop", "Laptop (reinstalled)", SigningKey::generate()});
        const auto m = f.members();
        CHECK(m.find("laptop")->removed);
        CHECK(m.find("laptop")->key == key);
        CHECK(std::ranges::count_if(m.refused, [](const Members::Refused& r) {
                  return r.machine == "laptop" && r.why == "a machine id joins once";
              }) == 2);
    }
}

TEST_CASE("An invite used again under a new machine id admits its computer again beside its other ids, the same "
          "everywhere",
          "[sync][members]")
{
    // The laptop joined as an editor (J1) and left, and was invited again as
    // a viewer (J2). It writes a join under another id by the invite it
    // first joined by (J3), as if made then: two uses of an invite made
    // apart, both admitted.
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto laptop = who("laptop");
        const auto first = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
        MemberLog(f.store, laptop, k_library).join(first);
        f.wrote("laptop", 3);
        MemberLog(f.store, laptop, k_library).leave();
        MemberLog(f.store, again_as(laptop, "laptop-2"), k_library)
            .join(read_invite(f.log.invite(Role::Viewer, k_expires, f.admin())));
        write_entry(f.store, again_as(laptop, machine), 1, json(first.invite.seen), "join",
                    {{"computer", {{"machine", machine}, {"key", laptop.key.public_key().base64()}, {"name", "laptop"}}},
                     {"invite", first.sealed}},
                    {{seventhslide::sync::k_signed_as_invite, &*first.secret}});
        const auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.refused.empty());
        // What it did before counts: its join, its files, its leave.
        CHECK(m.find("laptop")->removed);
        CHECK(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_have_written("laptop", 4));
        // On the list under both later ids, for an admin to remove one.
        const auto on = m.on_list(laptop.key.public_key());
        CHECK(on.size() == 2);
        // Its join placed first or last, the one the invite used again made
        // is the earlier entry: the one to remove.
        CHECK(m.earlier_entry(*m.find(machine)));
        CHECK_FALSE(m.earlier_entry(*m.find("laptop-2")));
        CHECK(m.find("laptop-2")->role == Role::Viewer);
        CHECK(m.find(machine)->role == Role::Editor);
        check_everywhere(f.store);
    };
    SECTION("its join placed first")
    {
        check("aa-laptop");
    }
    SECTION("its join placed last")
    {
        check("zz-laptop");
    }
}

namespace {

/// ``computer`` joins by ``invite``, written by hand: as if before any other
/// had, or as if having seen ``seen``.
void join_by_hand(seventhslide::sync::SyncStore& store, const Identity& computer,
                  const seventhslide::sync::SignedInvite& invite, json seen = nullptr)
{
    write_entry(store, computer, 1, seen.is_null() ? json(invite.invite.seen) : std::move(seen), "join",
                {{"computer", {{"machine", computer.machine}, {"key", computer.key.public_key().base64()}}},
                 {"invite", invite.sealed}},
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
}

}  // namespace

TEST_CASE("The code a computer joined by brings nobody back once it is removed or made a viewer", "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    const auto same_key = GENERATE(true, false);
    // Of two entries made apart, the lower machine id's is placed first.
    const std::string machine = GENERATE("aa-laptop", "zz-laptop");
    CAPTURE(removed, same_key, machine);
    Founded f;
    const auto laptop = who("laptop");
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, laptop, k_library).join(code);
    f.wrote("laptop", 3);
    const auto second = same_key ? again_as(laptop, machine) : who(machine);
    const auto end = [&](const std::string& id) {
        if (removed) {
            f.log.remove(id, f.admin());
        } else {
            f.log.set_role(id, Role::Viewer, f.admin());
        }
    };

    SECTION("used again apart from that, before it or after")
    {
        end("laptop");
        join_by_hand(f.store, second, code);
        CHECK(refused_for(f.members(), machine, "its invite was withdrawn"));
    }
    SECTION("used again having seen it")
    {
        end("laptop");
        join_by_hand(f.store, second, code, seen_in(f.store, ""));
        CHECK(refused_for(f.members(), machine, "used already"));
    }
    SECTION("used again once it moved to another machine id")
    {
        MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).move("laptop", 3);
        end("laptop-2");
        join_by_hand(f.store, second, code);
        CHECK(refused_for(f.members(), machine, "its invite was withdrawn"));
    }
    SECTION("used again once it joined by a later one")
    {
        const auto later = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
        MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).join(later);
        end("laptop-2");
        join_by_hand(f.store, second, GENERATE(true, false) ? code : later);
        CHECK(refused_for(f.members(), machine, "its invite was withdrawn"));
    }
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(machine) == nullptr);
    CHECK(m.refused.size() == 1);
    // What the admin did stands, and so does what the computer had written.
    const auto on = m.on_list(laptop.key.public_key());
    CHECK(on.size() == (removed ? 0 : 1));
    CHECK(std::ranges::all_of(on, [](const auto* member) { return member->role == Role::Viewer; }));
    CHECK(m.may_have_written("laptop", 3));
    CHECK_FALSE(m.may_have_written("laptop", 4));
    CHECK(m.invites.empty());
    check_everywhere(f.store);
}

TEST_CASE("Only the codes of the computer removed or made a viewer are withdrawn", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto waiting = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    const auto pew_code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, who("pew"), k_library).join(pew_code);
    f.admit(laptop, Role::Viewer);

    SECTION("not one waiting, nor another computer's")
    {
        f.log.remove("laptop", f.admin());
        const auto m = f.members();
        CHECK(m.invites_withdrawn.size() == 1);
        CHECK_FALSE(m.invites_withdrawn.contains(waiting.invite.id));
        CHECK_FALSE(m.invites_withdrawn.contains(pew_code.invite.id));
        CHECK(m.invites.contains(waiting.invite.id));
    }
    SECTION("none for one made an editor")
    {
        f.log.set_role("laptop", Role::Editor, f.admin());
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
        f.log.remove("laptop", SigningKey::generate());
        const auto m = f.members();
        CHECK(m.invites_withdrawn.empty());
        CHECK(m.refused.size() == 1);
        CHECK_FALSE(m.find("laptop")->removed);
        return;
    }
    CHECK(f.members().refused.empty());
    check_everywhere(f.store);
}

TEST_CASE("A code whose withdrawal is cancelled is withdrawn all the same by an admin who removes its computer",
          "[sync][members]")
{
    Founded f;
    const auto office = who("office");
    const auto choir = who("choir");
    const auto laptop = who("laptop");
    f.admit(office);
    f.admit(choir);
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, laptop, k_library).join(code);
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / "choir");
    copy_entries(f.store, apart);

    MemberLog(f.store, office, k_library).set_role("laptop", Role::Viewer, f.admin());
    f.log.set_role("laptop", Role::Editor, f.admin());
    f.log.remove("laptop", f.admin());
    MemberLog(apart, choir, k_library).remove("office", f.admin());
    copy_entries(apart, f.store);
    join_by_hand(f.store, again_as(laptop, "laptop-2"), code);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.on_list(laptop.key.public_key()).empty());
    CHECK(refused_for(m, "laptop-2", "its invite was withdrawn"));
    check_everywhere(f.store);
}

TEST_CASE("A computer whose removal could not be written after its code was withdrawn is on the list, to remove again",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    Founded f;
    f.admit(who("laptop"));
    FaultStore failing(f.dir.path / "sync");
    MemberLog log(failing, f.church, k_library);
    const auto end = [&] {
        if (removed) {
            log.remove("laptop", f.admin());
        } else {
            log.set_role("laptop", Role::Viewer, f.admin());
        }
    };
    {
        const auto full = failing.plan().scoped(
            {.ops = {StoreOp::Write}, .under = "members/church/", .skip = 1, .fault = Fault::WriteFails});
        CHECK_THROWS(end());
    }
    auto m = f.members();
    CHECK(m.find("laptop")->role == Role::Editor);
    CHECK_FALSE(m.find("laptop")->removed);
    CHECK(m.invites_withdrawn.size() == 1);
    end();
    m = f.members();
    CHECK(m.refused.empty());
    CHECK(m.find("laptop")->removed == removed);
    CHECK((removed || m.find("laptop")->role == Role::Viewer));
}

TEST_CASE("Whoever is on the list by the code of a computer removed or made a viewer stays, its files counting",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    const std::string machine = GENERATE("aa-other", "zz-other");
    CAPTURE(removed, machine);
    Founded f;
    const auto laptop = who("laptop");
    const auto code = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
    MemberLog(f.store, laptop, k_library).join(code);
    f.wrote("laptop", 2);
    auto admin = f.admin();
    std::string gone = "laptop";
    std::string stays = machine;

    SECTION("a computer given the same code")
    {
        join_by_hand(f.store, who(machine), code);
    }
    SECTION("the first by it, when the one with a copy of the code goes")
    {
        join_by_hand(f.store, who(machine), code);
        std::swap(gone, stays);
    }
    SECTION("the same computer, which joined by it twice")
    {
        join_by_hand(f.store, again_as(laptop, machine), code);
    }
    SECTION("one that has changed the password")
    {
        const auto other = who(machine);
        join_by_hand(f.store, other, code);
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
    const auto office = who("office");
    f.admit(office);
    seventhslide::test::TempDir dir;
    FolderStore at_office(dir.path / "office");
    copy_entries(f.store, at_office);
    const auto laptop = who("laptop");
    f.admit(laptop);
    const auto code = MemberLog(at_office, office, k_library).invite(Role::Editor, k_expires, f.admin());
    REQUIRE_FALSE(read_invite(code).invite.seen.contains("laptop"));

    FolderStore fresh(dir.path / "laptop");
    MemberLog(fresh, again_as(laptop, "laptop-2"), k_library).join(read_invite(code));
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
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find("laptop"), m.find("laptop-2")});
        CHECK(m.earlier_entry(*m.find("laptop")));
        CHECK_FALSE(m.earlier_entry(*m.find("laptop-2")));
    }
    check_everywhere(f.store);
}

TEST_CASE("A computer joins again by a new invite, the library deleted there or stopped", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.log.set_role("laptop", Role::Viewer, f.admin());
    f.log.set_role("laptop", Role::Editor, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore fresh(dir.path / "sync");
    SECTION("deleted there: its old id still on the list")
    {
        MemberLog(fresh, again_as(laptop, "laptop-2"), k_library)
            .join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin())));
    }
    SECTION("stopped there: it left")
    {
        MemberLog(f.store, laptop, k_library).leave();
        MemberLog(fresh, again_as(laptop, "laptop-2"), k_library)
            .join(read_invite(f.log.invite(Role::Editor, k_expires, f.admin())));
    }
    copy_entries(fresh, f.store);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.find("laptop")->removed);
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find("laptop-2")});
    CHECK(m.find("laptop-2")->role == Role::Editor);
    check_everywhere(f.store);
}

TEST_CASE("A machine id a computer leaves by joining again keeps the change files its invite's maker had",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 3);
    const auto rejoin = [&](const std::string& machine, Role role) {
        MemberLog(f.store, again_as(laptop, machine), k_library).join(read_invite(f.log.invite(role, k_expires, f.admin())));
    };

    SECTION("as an editor, then as a viewer: neither id it left counts more")
    {
        rejoin("laptop-2", Role::Editor);
        f.wrote("laptop-2", 2);
        rejoin("laptop-3", Role::Viewer);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_have_written("laptop", 4));
        CHECK_FALSE(m.may_have_written("laptop", 10));
        CHECK(m.may_have_written("laptop-2", 2));
        CHECK_FALSE(m.may_have_written("laptop-2", 3));
        CHECK_FALSE(m.may_have_written("laptop-3", 1));
    }
    SECTION("as a viewer: the editor's files it had up to then still count")
    {
        rejoin("laptop-2", Role::Viewer);
        const auto m = f.members();
        CHECK(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_have_written("laptop", 4));
    }
    check_everywhere(f.store);
}

TEST_CASE("Removing or demoting one of a computer's ids leaves its other one's files as they were",
          "[sync][members]")
{
    // The laptop on the list twice: an earlier entry, and a later join by
    // an invite that had not seen it.
    Founded f;
    const auto laptop = who("laptop");
    const auto made_first = f.log.invite(Role::Editor, k_expires, f.admin());
    f.admit(laptop);
    MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).join(read_invite(made_first));
    REQUIRE(f.members().on_list(laptop.key.public_key()).size() == 2);
    f.wrote("laptop", 2);
    f.wrote("laptop-2", 2);

    f.log.remove("laptop", f.admin());
    f.wrote("laptop-2", 4);
    auto m = f.members();
    CHECK(m.may_have_written("laptop", 2));
    CHECK_FALSE(m.may_have_written("laptop", 3));
    CHECK(m.may_have_written("laptop-2", 4));
    f.log.set_role("laptop-2", Role::Viewer, f.admin());
    m = f.members();
    CHECK(m.may_have_written("laptop-2", 4));
    CHECK_FALSE(m.may_have_written("laptop-2", 5));
    check_everywhere(f.store);
}

TEST_CASE("An admin's change to an id its computer left by joining again, made apart, counts as placed before the "
          "join, whichever is",
          "[sync][members]")
{
    // The office, not having heard of the laptop joining again, makes its
    // old id a viewer and removes it, having two of its files where the
    // invite's maker had three. Of two entries neither had seen, the lower
    // machine id's is placed first.
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto office = who("office");
        const auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        f.wrote("laptop", 3);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / "office");
        copy_entries(f.store, at_office);
        for (std::int64_t n = 1; n <= 2; ++n) {
            at_office.write(Numbered::Changes, "laptop", n, "{}");
        }
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        FolderStore fresh(dir.path / "laptop");
        MemberLog(fresh, again_as(laptop, machine), k_library).join(read_invite(code));
        MemberLog(at_office, office, k_library).set_role("laptop", Role::Viewer, f.admin());
        MemberLog(at_office, office, k_library).set_key_holder("laptop", true, f.admin());
        MemberLog(at_office, office, k_library).remove("laptop", f.admin());
        copy_entries(fresh, f.store);
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find("laptop")->removed);
        CHECK(m.may_have_written("laptop", 2));
        CHECK_FALSE(m.may_have_written("laptop", 3));
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(machine)});
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check("aa-laptop");
    }
    SECTION("the office's entries placed first")
    {
        check("zz-laptop");
    }
}

TEST_CASE("A leave made apart from a join again keeps no more files than the join's invite, whichever is placed first",
          "[sync][members]")
{
    // The laptop, deleted there, joins again by an invite made when the
    // church had three of its files; its leave, written with five where it
    // was, had not reached the church.
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto laptop = who("laptop");
        f.admit(laptop);
        f.wrote("laptop", 3);
        seventhslide::test::TempDir dir;
        FolderStore at_laptop(dir.path / "laptop");
        copy_entries(f.store, at_laptop);
        for (std::int64_t n = 1; n <= 5; ++n) {
            at_laptop.write(Numbered::Changes, "laptop", n, "{}");
        }
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        MemberLog(at_laptop, laptop, k_library).leave();
        FolderStore fresh(dir.path / "again");
        MemberLog(fresh, again_as(laptop, machine), k_library).join(read_invite(code));
        copy_entries(at_laptop, f.store);
        copy_entries(fresh, f.store);
        const auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find("laptop")->removed);
        CHECK(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_have_written("laptop", 4));
        check_everywhere(f.store);
    };
    SECTION("the join placed first")
    {
        check("aa-laptop");
    }
    SECTION("the leave placed first")
    {
        check("zz-laptop");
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
    // An invite that does not say how many files its maker had is one of an
    // earlier SeventhSlide too.
    auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin())).invite.to_json();
    invite.erase("files");
    CHECK_THROWS_WITH(read_invite(seal(invite, {{k_signed_as_admin, &f.admin()}})),
                      ContainsSubstring("older SeventhSlide"));
}

TEST_CASE("An entry that saw one not here waits for it", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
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
    CHECK(m.find("laptop") != nullptr);
}

TEST_CASE("A hostile entry is refused, and the list goes on", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    const auto stranger = who("stranger");

    SECTION("a name that is not text")
    {
        const auto invite = read_invite(f.log.invite(Role::Editor, k_expires, f.admin()));
        write_entry(f.store, stranger, 1, seen_in(f.store, "stranger"), "join",
                    {{"computer", {{"machine", "stranger"}, {"key", stranger.key.public_key().base64()}, {"name", 5}}},
                     {"invite", invite.sealed}},
                    {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
        const auto m = f.members();
        CHECK(m.find("stranger") == nullptr);
        CHECK(refused_for(m, "stranger", "name is not text"));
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
        CHECK(m.waiting[0].machine == "laptop");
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
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 3);
    f.log.set_role("laptop", Role::Viewer, f.admin());
    f.log.set_key_holder("laptop", true, f.admin());
    f.log.set_size_limit(5, f.admin());
    MemberLog(f.store, laptop, k_library).rename("Laptop");
    MemberLog(f.store, laptop, k_library).set_addresses({"10.0.0.9:8766"});
    const auto moved = again_as(laptop, "laptop-2");
    MemberLog(f.store, moved, k_library).move("laptop", 3);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    const auto* left = m.find("laptop");
    REQUIRE(left != nullptr);
    CHECK(left->removed);
    CHECK(m.may_have_written("laptop", 3));
    CHECK_FALSE(m.may_have_written("laptop", 4));
    const auto* now = m.find("laptop-2");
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
    CHECK_FALSE(m.may_have_written("laptop-2", 1));
    CHECK(m.on_list(laptop.key.public_key()) == std::vector{now});
    CHECK(m.size_limit == 5);
    const auto read = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(read.now() != nullptr);
    CHECK(seventhslide::sync::came_in_here(*read.now(), "laptop-2"));
    CHECK(seventhslide::sync::joined_here(*read.now(), "laptop-2"));
    // The gate lets the move in by the key it gives.
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    for (const auto& machine : f.store.machines(Numbered::Members)) {
        if (machine != "laptop-2") {
            for (const auto n : f.store.sequences(Numbered::Members, machine)) {
                elsewhere.write(Numbered::Members, machine, n, f.store.read(Numbered::Members, machine, n));
            }
        }
    }
    CHECK_NOTHROW(Gate(read_members(elsewhere, k_library))
                      .member_entry("laptop-2", 1, f.store.read(Numbered::Members, "laptop-2", 1)));
    check_everywhere(f.store);
}

TEST_CASE("A computer moves only from an id of its own on the list, and to a new one", "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    const auto office = who("office");
    f.admit(laptop);
    f.admit(office);

    SECTION("another computer's id")
    {
        write_entry(f.store, again_as(office, "office-2"), 1, seen_in(f.store, "office-2"), "move",
                    {{"computer", {{"machine", "office-2"}, {"key", office.key.public_key().base64()}, {"name", "x"}}},
                     {"from", "laptop"},
                     {"files_kept", 0}},
                    {});
        const auto m = f.members();
        CHECK(refused_for(m, "office-2", "not this computer's"));
        CHECK(m.find("office-2") == nullptr);
        CHECK_FALSE(m.find("laptop")->removed);
    }
    SECTION("an id off the list")
    {
        MemberLog(f.store, laptop, k_library).leave();
        CHECK_THROWS(MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).move("laptop", 0));
        write_entry(f.store, again_as(laptop, "laptop-2"), 1, seen_in(f.store, "laptop-2"), "move",
                    {{"computer", {{"machine", "laptop-2"}, {"key", laptop.key.public_key().base64()}, {"name", "x"}}},
                     {"from", "laptop"},
                     {"files_kept", 0}},
                    {});
        const auto m = f.members();
        CHECK(refused_for(m, "laptop-2", "off the list"));
        CHECK(m.find("laptop-2") == nullptr);
    }
    SECTION("to an id on the list")
    {
        MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).move("laptop", 0);
        MemberLog(f.store, again_as(laptop, "laptop-3"), k_library).move("laptop-2", 0);
        write_entry(f.store, again_as(laptop, "laptop-2"), 2, seen_in(f.store, "laptop-2"), "move",
                    {{"computer", {{"machine", "laptop-2"}, {"key", laptop.key.public_key().base64()}, {"name", "x"}}},
                     {"from", "laptop-3"},
                     {"files_kept", 0}},
                    {});
        const auto m = f.members();
        INFO(describe(m));
        CHECK_FALSE(m.find("laptop-3")->removed);
        CHECK(m.find("laptop-2")->removed);
        CHECK(m.refused.size() == 1);
    }
    // Signed by another key than the one it gives, it is not let in.
    SECTION("signed by another")
    {
        seventhslide::test::TempDir dir;
        FolderStore other(dir.path / "sync");
        write_entry(other, again_as(office, "laptop-2"), 1, seen_in(f.store, "laptop-2"), "move",
                    {{"computer", {{"machine", "laptop-2"}, {"key", laptop.key.public_key().base64()}, {"name", "x"}}},
                     {"from", "laptop"},
                     {"files_kept", 0}},
                    {});
        CHECK_THROWS(Gate(f.members()).member_entry("laptop-2", 1, other.read(Numbered::Members, "laptop-2", 1)));
    }
}

TEST_CASE("What an admin did to a computer apart from its move holds for the id it moved to, whichever is placed "
          "first",
          "[sync][members]")
{
    // The office, not having heard of the laptop moving, makes it a viewer
    // holding the admin key, having two of its files where it had three. Of
    // two entries neither had seen, the lower machine id's is placed first.
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto office = who("office");
        const auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        f.wrote("laptop", 3);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / "office");
        copy_entries(f.store, at_office);
        for (std::int64_t n = 1; n <= 2; ++n) {
            at_office.write(Numbered::Changes, "laptop", n, "{}");
        }
        MemberLog(f.store, again_as(laptop, machine), k_library).move("laptop", 3);
        MemberLog(at_office, office, k_library).set_role("laptop", Role::Viewer, f.admin());
        MemberLog(at_office, office, k_library).set_key_holder("laptop", true, f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.refused.empty());
        const auto* now = m.find(machine);
        REQUIRE(now != nullptr);
        CHECK_FALSE(now->removed);
        CHECK(now->role == Role::Viewer);
        CHECK(now->holds_admin_key);
        CHECK(m.find("laptop")->removed);
        CHECK(m.may_have_written("laptop", 2));
        CHECK_FALSE(m.may_have_written("laptop", 3));
        CHECK_FALSE(m.may_have_written(machine, 1));
        check_everywhere(f.store);
    };
    SECTION("the move placed first")
    {
        check("aa-laptop");
    }
    SECTION("the office's entries placed first")
    {
        check("zz-laptop");
    }
}

TEST_CASE("A computer removed while it was apart stays removed, whichever is placed first", "[sync][members]")
{
    const auto check = [](const std::string& machine) {
        Founded f;
        const auto office = who("office");
        const auto laptop = who("laptop");
        f.admit(office);
        f.admit(laptop);
        seventhslide::test::TempDir dir;
        FolderStore at_office(dir.path / "office");
        copy_entries(f.store, at_office);
        MemberLog(f.store, again_as(laptop, machine), k_library).move("laptop", 0);
        MemberLog(at_office, office, k_library).remove("laptop", f.admin());
        copy_entries(at_office, f.store);
        const auto m = f.members();
        INFO(machine << ": " << describe(m));
        CHECK(m.find("laptop")->removed);
        CHECK(m.find(machine) == nullptr);
        CHECK(m.on_list(laptop.key.public_key()).empty());
        CHECK(refused_for(m, machine, "removal"));
        check_everywhere(f.store);
    };
    SECTION("the move placed first")
    {
        check("aa-laptop");
    }
    SECTION("the removal placed first")
    {
        check("zz-laptop");
    }
}

TEST_CASE("A computer moving keeps of the id it leaves only the change files the snapshot it takes holds",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    f.admit(laptop);
    f.wrote("laptop", 5);
    // Let go of past what the snapshot holds here, or not: the same.
    const auto dropped = GENERATE(std::int64_t{0}, std::int64_t{2}, std::int64_t{4});
    if (dropped > 0) {
        f.store.drop_changes_through("laptop", dropped);
    }
    MemberLog(f.store, again_as(laptop, "laptop-2"), k_library).move("laptop", 2);
    const auto m = f.members();
    CHECK(m.may_have_written("laptop", 2));
    CHECK_FALSE(m.may_have_written("laptop", 3));
}

TEST_CASE("A computer is turned away when an entry of its own was refused or cancelled, not while its join waits",
          "[sync][members]")
{
    Founded f;
    const auto laptop = who("laptop");
    // Its join saw an entry not here yet: it waits.
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    copy_entries(f.store, elsewhere);
    MemberLog(elsewhere, f.church, k_library).set_size_limit(1, f.admin());
    MemberLog(elsewhere, laptop, k_library)
        .join(read_invite(MemberLog(elsewhere, f.church, k_library).invite(Role::Editor, k_expires, f.admin())));
    for (const auto n : elsewhere.sequences(Numbered::Members, "laptop")) {
        f.store.write(Numbered::Members, "laptop", n, elsewhere.read(Numbered::Members, "laptop", n));
    }
    auto m = f.members();
    REQUIRE(m.find("laptop") == nullptr);
    REQUIRE_FALSE(m.waiting.empty());
    CHECK_FALSE(m.turned_away("laptop"));
    // The church removed it, and its move made apart from that is cancelled.
    copy_entries(elsewhere, f.store);
    REQUIRE(f.members().find("laptop") != nullptr);
    CHECK_FALSE(f.members().turned_away("laptop"));
    seventhslide::test::TempDir moved_dir;
    FolderStore at_laptop(moved_dir.path / "sync");
    copy_entries(f.store, at_laptop);
    f.log.remove("laptop", f.admin());
    MemberLog(at_laptop, again_as(laptop, "laptop-2"), k_library).move("laptop", 0);
    copy_entries(at_laptop, f.store);
    m = f.members();
    CHECK(m.turned_away("laptop"));
    CHECK(m.find("laptop-2") == nullptr);
    CHECK(m.turned_away("laptop-2"));
    CHECK_FALSE(m.turned_away("church"));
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
    f.admit(who("laptop"));
    const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
    const auto before = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(before.now() != nullptr);
    REQUIRE(before.unreadable().empty());
    REQUIRE(before.now()->find("laptop") != nullptr);

    // A new computer's entry that will not read, written through another
    // store on the folder: none of it is known to this one.
    const auto pew = who("pew");
    FolderStore elsewhere(f.dir.path / "sync");
    MemberLog(elsewhere, pew, k_library).join(read_invite(code));
    const auto entry = f.dir.path / "sync" / "members" / "pew" / "0000000001.json";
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
        CHECK(read.known().find("laptop") != nullptr);
        CHECK(read.known().find("pew") == nullptr);
        CHECK(read.known().heads == before.now()->heads);
        CHECK(read.entries() == before.entries());
        CHECK_THROWS_AS(read_members(f.store, k_library), StoreUnreadable);
    }
    const auto after = seventhslide::sync::member_list(f.store, k_library);
    REQUIRE(after.now() != nullptr);
    CHECK(after.unreadable().empty());
    CHECK(after.now()->find("pew") != nullptr);

    // Nor while the list's folder cannot be listed.
    seventhslide::test::UnlistableFolder unlistable(f.dir.path / "sync" / "members");
    REQUIRE(unlistable.unlistable());
    const auto unlisted = seventhslide::sync::member_list(f.store, k_library);
    CHECK(unlisted.now() == nullptr);
    CHECK_THAT(unlisted.unreadable(), ContainsSubstring((f.dir.path / "sync" / "members").string()));
    CHECK(unlisted.known().find("pew") != nullptr);
}
#endif

#if !defined(_WIN32)
// The fonts and Bibles shipped with the program are copied into a library
// only where it was made (``SyncController``): a store that has not read the
// list whole yet knows of no join entry, which must not read as "made here".
TEST_CASE("Whether a library was made here is not known while its list cannot be read", "[sync][members]")
{
    Founded f;
    f.admit(who("laptop"));
    // As a store opened anew, before it has read the list.
    FolderStore fresh(f.dir.path / "sync");
    {
        seventhslide::test::UnlistableFolder unlistable(f.dir.path / "sync" / "members");
        if (!unlistable.unlistable()) {
            SKIP("Permissions do not stop this user from listing a folder");
        }
        CHECK(!seventhslide::sync::made_here(seventhslide::sync::member_list(fresh, k_library), "laptop").has_value());
        CHECK(!seventhslide::sync::made_here(seventhslide::sync::member_list(fresh, k_library), "church").has_value());
    }
    const auto read = seventhslide::sync::member_list(fresh, k_library);
    CHECK(seventhslide::sync::made_here(read, "laptop") == std::optional(false));
    CHECK(seventhslide::sync::made_here(read, "church") == std::optional(true));
}
#endif
