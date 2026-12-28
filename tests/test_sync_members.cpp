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
#include <memory>
#include <optional>
#include <ranges>
#include <set>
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
using seventhslide::test::copy_member_entries;
using seventhslide::test::entries_of;
using seventhslide::test::entry_digest;
using seventhslide::test::entry_machines;
using seventhslide::test::entry_numbers;
using seventhslide::test::entry_text;
using seventhslide::test::EntryStore;
using seventhslide::test::joining;
using seventhslide::test::keep_entry;
using seventhslide::test::last_entries;
using seventhslide::test::member_entry;
using seventhslide::test::MemberLog;
using seventhslide::test::moving;
using seventhslide::test::set_entry_aside;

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

/// An entry of the library written by hand (``write_member_entry``).
void write_entry(seventhslide::sync::SyncStore& store, const Identity& by, std::int64_t sequence, json seen,
                 const std::string& kind, json fields,
                 std::vector<std::pair<std::string_view, const SigningKey*>> signers)
{
    seventhslide::test::write_member_entry(store, k_library, by, sequence, std::move(seen), kind, std::move(fields),
                                           std::move(signers));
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

/// What an entry names that is written now, with all there is in ``store``.
json seen_in(FolderStore& store)
{
    return read_members(store, k_library).ends;
}

/// The refused and waiting entries, for a failing test to say.
std::string describe(const Members& m)
{
    std::string out;
    for (const auto& r : m.refused) {
        out += r.entry.machine + ":" + std::to_string(r.entry.sequence) + " refused: " + r.why + "\n";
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
        return r.entry.machine == machine && r.why.find(why) != std::string::npos;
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

/// ``text`` put to the gate of ``store``, which computer ``machine`` has: let in as the
/// entry it is, or as the one named ``as``.
void offer(FolderStore& store, const std::string& text, const std::string& machine = "church", std::string as = {})
{
    if (as.empty()) {
        as = seventhslide::sync::entry_name(text).digest;
    }
    seventhslide::sync::EntryGate(store, k_library, machine).check(as, text);
}

/// The entries of ``from`` that ``to`` lacks, taken as the link takes them.
void take_entries(FolderStore& from, FolderStore& to)
{
    const auto have = seventhslide::sync::member_list(to, k_library).ends();
    seventhslide::sync::EntryGate gate(to, k_library, "church");
    for (const auto& name : seventhslide::sync::member_list(from, k_library).beyond(have)) {
        if (!seventhslide::sync::member_list(to, k_library).has(name.digest)) {
            gate.check(name.digest, from.read_entry(name));
            gate.keep();
        }
    }
}

/// Every entry of ``from`` copied into ``to`` the other way round: the
/// computers last to first, the newest of each first, the list read after
/// each, though it cannot be told before the last of them has come.
void copy_entries_backwards(FolderStore& from, FolderStore& to)
{
    for (const auto& name : from.entries() | std::views::reverse) {
        to.write_entry(name, from.read_entry(name));
        (void)seventhslide::sync::member_list(to, k_library);
    }
}

/// What a list says of its entries and invites.
json said(const Members& m)
{
    json out{{"ends", m.ends}, {"used", m.invites_used}, {"withdrawn", m.invites_withdrawn}};
    for (const auto& r : m.refused) {
        out["refused"].push_back({r.entry.digest, r.why});
    }
    for (const auto& [id, made] : m.invites) {
        out["invites"][id] = {seventhslide::sync::role_name(made.role), made.expires, made.made_by};
    }
    return out;
}

/// The list ``from`` resolves to, as two other computers have it: one given
/// the entries in order, the other the other way round.
void check_everywhere(FolderStore& from)
{
    seventhslide::test::TempDir dir;
    FolderStore in_order(dir.path / "in_order");
    FolderStore backwards(dir.path / "backwards");
    copy_member_entries(from, in_order);
    copy_entries_backwards(from, backwards);
    const auto here = read_members(from, k_library);
    for (auto* store : {&in_order, &backwards}) {
        const auto there = read_members(*store, k_library);
        INFO(describe(there));
        CHECK(said(there) == said(here));
        CHECK(there.waiting.empty());
        CHECK(there.admin == here.admin);
        CHECK(there.recovery == here.recovery);
        CHECK(there.recovery_sure == here.recovery_sure);
        CHECK(there.size_limit == here.size_limit);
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
        CHECK(entry_machines(store).empty());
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
    set_entry_aside(writer, laptop.machine, 1);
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
        copy_member_entries(f.store, store);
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
        CHECK(after.refused[0].entry.machine == intruder.machine);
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
        CHECK(entry_numbers(f.store, again.machine) == std::vector<std::int64_t>{1});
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
    CHECK(read_invite(code).invite.seen == std::vector{entry_digest(church_store, church.machine, 2)});

    // The laptop writes its join into a store with nothing else in it yet, or
    // with the list from before the password changed.
    FolderStore laptop_store{dir.path / "laptop"};
    const bool had_list = GENERATE(false, true);
    if (had_list) {
        keep_entry(laptop_store, entry_text(church_store, church.machine, 1));
    }
    auto laptop = who("laptop");
    join(laptop_store, laptop, read_invite(code));
    {
        const auto alone = read_members(laptop_store, k_library);
        CHECK(alone.founded() == had_list);
        REQUIRE(alone.waiting.size() == 1);  // for what the invite saw
    }
    copy_member_entries(church_store, laptop_store);
    copy_member_entries(laptop_store, church_store);
    for (auto* store : {&church_store, &laptop_store}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.waiting.empty());
        REQUIRE(m.find(laptop.machine) != nullptr);
        CHECK(m.find(laptop.machine)->role == Role::Editor);
    }
}

TEST_CASE("A new password signs nothing on a computer whose list has not heard of it, and all once it has",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    const auto changed = f.log.replace_admin("roses of sharon", f.admin(), k_quick);

    // The locked key may come before the entry that gives it.
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "laptop");
    const auto log = MemberLog(store, laptop, k_library);
    const auto key_of_founding = f.admin().public_key().fingerprint();
    store.write_admin_key(key_of_founding, f.store.read_admin_key(key_of_founding));
    const auto key = changed.admin.public_key().fingerprint();
    store.write_admin_key(key, f.store.read_admin_key(key));
    keep_entry(store, entry_text(f.store, "church", 1));
    REQUIRE(log.members().founded());
    CHECK_FALSE(log.unlock_admin("roses of sharon").has_value());

    copy_member_entries(f.store, store);
    const auto admin = log.unlock_admin("roses of sharon");
    REQUIRE(admin.has_value());
    MemberLog(store, laptop, k_library).set_size_limit(5, *admin);
    const auto m = log.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.size_limit == 5);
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
    write_entry(f.store, forged, 2, seen_in(f.store), "leave", json{{"files_kept", 0}}, {});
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
    write_entry(f.store, forged, 2, seen_in(f.store), "name", json{{"name", "Mine"}}, {});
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
    // no entry, and the name before stands.
    const std::vector<std::string> bad{"\x1b]52;c;cm0gLXJmIH4K\x07", "Stage\nDisplay",
                                       std::string(seventhslide::sync::k_longest_computer_name + 1, 'a')};
    for (const auto& name : bad) {
        const auto entry = member_entry(f.store, k_library, pew, 3, json::object(), "name", {{"name", name}}, {});
        CHECK_THROWS_WITH(offer(f.store, entry), ContainsSubstring("no name a computer may go by"));
    }
    const auto m = f.members();
    CHECK(m.find(pew.machine)->name == "Stage Display");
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
    copy_member_entries(f.store, store);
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
    write_entry(f.store, forged, 2, seen_in(f.store), "addresses",
                json{{"addresses", {"203.0.113.9:8766"}}}, {});
    write_entry(f.store, laptop, 4, seen_in(f.store), "addresses",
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
        CHECK(refused_for(m, pew.machine, "may not"));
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
    copy_member_entries(f.store, laptop_store);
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
    copy_member_entries(laptop_store, f.store);
    copy_member_entries(f.store, laptop_store);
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
        copy_member_entries(f.store, apart);
        join(apart, turned, code);
        f.log.withdraw_invite(code.invite.id, f.admin());
        copy_member_entries(apart, f.store);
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
    }
    SECTION("member list entries")
    {
        seventhslide::test::TempDir dir;
        FolderStore other(dir.path / "sync");
        copy_member_entries(f.store, other);
        // Genuine entries are let in, whether or not they count: that is the
        // list's to say, the same everywhere. A viewer's admin work.
        MemberLog(other, pew, k_library).set_size_limit(1, f.admin());
        const auto work = entry_text(other, pew.machine, 2);
        CHECK_NOTHROW(offer(f.store, work));
        // Not under another's name.
        CHECK_THROWS_WITH(offer(f.store, work, "church", entry_digest(f.store, pew.machine, 1)),
                          ContainsSubstring("not the one asked for"));
        // The next of a computer's is signed by it, and names the one before.
        const Identity posing{pew.machine, pew.machine, SigningKey::generate()};
        const auto name = [&](const Identity& writer, std::int64_t sequence, const json& seen) {
            return member_entry(f.store, k_library, writer, sequence, seen, "name", {{"name", "x"}}, {});
        };
        CHECK_THROWS_WITH(offer(f.store, name(posing, 2, json::object())),
                          ContainsSubstring("names no entry before it"));
        CHECK_THROWS_WITH(offer(f.store, name(pew, 1, json::object())), ContainsSubstring("its own first entry"));
        // One that names an entry not here waits for that.
        CHECK_THROWS_AS(offer(f.store, name(pew, 3, json::object())), seventhslide::sync::NotYet);
        // There is one founding.
        FolderStore usurped(dir.path / "usurped");
        MemberLog(usurped, who("usurper"), k_library).found(k_passphrase, k_quick);
        CHECK_THROWS_WITH(offer(f.store, entry_text(usurped, "usurper", 1)), ContainsSubstring("founded already"));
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
    const auto founding = entry_text(f.store, "church", 1);
    CHECK(invite.invite.founding == seventhslide::sync::entry_name(founding).digest);
    CHECK(f.members().founding == invite.invite.founding);

    seventhslide::test::TempDir dir;
    FolderStore laptop(dir.path / "laptop");
    auto joiner = who("laptop");
    join(laptop, joiner, invite);
    // A computer it joins through founds a library of its own under the
    // library's uid, under a machine id that comes before any other.
    FolderStore forged(dir.path / "forged");
    MemberLog(forged, {"-", "Usurper", SigningKey::generate()}, k_library).found(k_passphrase, k_quick);
    CHECK_THROWS_AS(offer(laptop, entry_text(forged, "-", 1), joiner.machine), seventhslide::sync::NotYet);
    // Nor is any let in where no entry names one.
    FolderStore empty(dir.path / "empty");
    CHECK_THROWS_AS(offer(empty, founding, joiner.machine), seventhslide::sync::NotYet);
    // The church's entries come, one after the other.
    seventhslide::sync::EntryGate gate(laptop, k_library, joiner.machine);
    for (const auto& name : seventhslide::sync::member_list(f.store, k_library).beyond({})) {
        REQUIRE_NOTHROW(gate.check(name.digest, f.store.read_entry(name)));
        gate.keep();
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
    CHECK_THROWS_WITH(offer(laptop, entry_text(forged, "-", 1), joiner.machine), ContainsSubstring("founded already"));
}

TEST_CASE("Of two foundings that may be the library's, the one let in first keeps the other out", "[sync][members]")
{
    Founded f;
    seventhslide::test::TempDir dir;
    FolderStore laptop(dir.path / "laptop");
    auto joiner = who("laptop");
    join(laptop, joiner, f.invited());
    FolderStore other(dir.path / "other");
    MemberLog(other, {"-", "Usurper", SigningKey::generate()}, k_library).found(k_passphrase, k_quick);
    // A damaged file goes by the other's name: a good one may take its place.
    const auto text = entry_text(other, "-", 1);
    laptop.write_entry(seventhslide::sync::entry_name(text), "damaged");
    REQUIRE_NOTHROW(offer(laptop, text, joiner.machine));

    seventhslide::sync::EntryGate gate(laptop, k_library, joiner.machine);
    const auto founding = entry_text(f.store, "church", 1);
    gate.check(seventhslide::sync::entry_name(founding).digest, founding);
    gate.keep();
    CHECK_THROWS_WITH(gate.check(seventhslide::sync::entry_name(text).digest, text),
                      ContainsSubstring("founded already"));
}

TEST_CASE("A member list entry is of a size an honest one is, and a computer joins by an invite the list's admin "
          "key signed",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "other");

    // A viewer names itself, with its picture.
    const auto named = [&](const std::string& name, const std::string& image) {
        json body{{"format", seventhslide::sync::k_member_format},
                  {"library", k_library},
                  {"machine", pew.machine},
                  {"sequence", 2},
                  {"seen", seen_in(f.store)},
                  {"time", "2026-01-01T00:00:00Z"},
                  {"kind", "name"},
                  {"name", name}};
        if (!image.empty()) {
            body["picture"] = {{"image", image}};
        }
        return seventhslide::sync::seal_entry(body, {{k_signed_as_computer, &pew.key}});
    };
    CHECK_NOTHROW(offer(f.store, named("Pew", {})));
    CHECK_NOTHROW(
        offer(f.store, named("Pew", std::string(seventhslide::sync::k_largest_picture, 'A'))));
    const auto too_large = ContainsSubstring("larger than any is");
    CHECK_THROWS_WITH(offer(f.store, named(std::string(1024 * 1024, 'a'), {})), too_large);
    const std::string large_picture(seventhslide::sync::k_largest_name_entry, 'A');
    CHECK_THROWS_WITH(offer(f.store, named("Pew", large_picture)), too_large);
    const std::string long_name(seventhslide::sync::k_longest_computer_name + 1, 'a');
    CHECK_THROWS_WITH(offer(f.store, named(long_name, {})),
                      ContainsSubstring("no name a computer may go by"));
    // Any other entry has room for what an honest one says, and no more.
    const json padded{{"addresses", json::array()},
                      {"pad", std::string(seventhslide::sync::k_largest_member_entry, 'a')}};
    CHECK_THROWS_WITH(offer(f.store, member_entry(f.store, k_library, pew, 2, seen_in(f.store),
                                                                      "addresses", padded, {})),
                      too_large);
    // Nor is one written here that no other computer would take.
    CHECK_THROWS(MemberLog(f.store, pew, k_library)
                     .rename("Pew", {{}, {}, std::string(seventhslide::sync::k_largest_name_entry, 'A')}));

    // Joining under a new machine id: by an invite the list's admin key
    // signed, that the entry proves it holds.
    auto good = who("good");
    join(other, good, f.invited());
    CHECK_NOTHROW(offer(f.store, entry_text(other, good.machine, 1)));
    // By one no admin key of the list's signed: a genuine entry, for the list to refuse.
    seventhslide::sync::Invite forged;
    forged.library = k_library;
    forged.expires = k_expires;
    forged.id = "0000000000000000";
    forged.founding = f.members().founding;
    forged.seen = {forged.founding};
    auto forger = who("forger");
    join(other, forger, read_invite(seventhslide::sync::invite_code(forged, SigningKey::generate())));
    CHECK_NOTHROW(offer(f.store, entry_text(other, forger.machine, 1)));
    // Without proof of holding it, or an invite at all: refused.
    const auto real = f.invited();
    const auto cheat = joining(who("cheat"), real);
    const auto one_time = SigningKey::generate();
    const auto offered = [&](const Identity& by, const json& fields, const SigningKey& proof,
                             std::int64_t sequence = 1) {
        offer(f.store, member_entry(f.store, k_library, by, sequence, json::object(), "join", fields,
                                    {{seventhslide::sync::k_signed_as_invite, &proof}}));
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
    // Moving to a machine id that does not follow the one it moves from; to the one that does.
    const auto moves_to = [&](const Identity& to) {
        offer(f.store, member_entry(
                           f.store, k_library, to, 1, {{pew.machine, 1}}, "move",
                           {{"computer", {{"machine", to.machine}, {"key", to.key.public_key().base64()}}},
                            {"from", pew.machine},
                            {"files_kept", 0}},
                           {}));
    };
    CHECK_THROWS_WITH(moves_to(moving(moving(pew))), ContainsSubstring("not the one it moves to"));
    CHECK_NOTHROW(moves_to(moving(pew)));
}

TEST_CASE("A thousand turns of entries two computers wrote are placed as before, each entry read once",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    std::int64_t entries = 0;
    for (const auto& machine : entry_machines(f.store)) {
        for (const auto n : entry_numbers(f.store, machine)) {
            keep_entry(store, entry_text(f.store, machine, n));
            ++entries;
        }
    }
    // Each renames itself having seen the other's last: every entry comes
    // after one of the other's, the deepest order there is.
    constexpr int k_turns = 1000;
    auto church_n = entry_numbers(store, "church").back();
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
    CHECK(m.ends == std::vector{entry_digest(store, laptop.machine, laptop_n)});
    CHECK(store.member_reads == entries);
    // One more comes: only it is read, and the list resolved again from
    // what was read already.
    write_entry(store, laptop, laptop_n + 1, {{"church", church_n}}, "name", {{"name", "Laptop"}}, {});
    const auto again = read_members(store, k_library);
    CHECK(again.find(laptop.machine)->name == "Laptop");
    CHECK(again.ends == std::vector{entry_digest(store, laptop.machine, laptop_n + 1)});
    CHECK(store.member_reads == entries + 1);
}

TEST_CASE("Thousands of moves, each having seen all before it, are placed in one read", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    for (const auto& machine : entry_machines(f.store)) {
        for (const auto n : entry_numbers(f.store, machine)) {
            keep_entry(store, entry_text(f.store, machine, n));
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
                    {"seen", seen_in(f.store)},
                    {"time", "2026-01-01T00:00:00Z"},
                    {"kind", "name"},
                    {"name", "Pew"},
                    {"signers", {{k_signed_as_computer, pew.key.public_key().base64()}}}};
    CHECK_NOTHROW(offer(f.store, sealed(name.dump(), pew.key)));
    CHECK_THROWS_WITH(offer(f.store, sealed(padded(name), pew.key), "church", std::string(64, 'a')),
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
        const auto next = static_cast<std::int64_t>(entry_numbers(f.store, "church").size()) + 1;
        write_entry(f.store, f.church, next, seen_in(f.store), kind, std::move(fields),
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
        return seventhslide::sync::write_change_file({library, by.computer, "2026-12-25T10:00:00Z"}, file, by.key).text;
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
        const auto next = static_cast<std::int64_t>(entry_numbers(f.store, "church").size()) + 1;
        write_entry(f.store, f.church, next, seen_in(f.store), kind, fields,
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
    const auto apart = seen_in(f.store);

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

TEST_CASE("A removal that does not count ends nobody's say", "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    // Its id comes before the church's, or after it.
    auto other = who(GENERATE(as<std::string>(), "ben", "laptop"));
    f.admit(other);
    CAPTURE(other.computer);

    // The church removes the other, which removes Ada, neither having heard of
    // the other's. Its own is placed before the church's, or after it.
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / "sync");
    copy_member_entries(f.store, apart);
    MemberLog others(apart, other, k_library);
    const int names = GENERATE(0, 3);
    CAPTURE(names);
    for (int i = 0; i < names; ++i) {
        others.rename("Named " + std::to_string(i));
    }
    others.remove(ada.machine, f.admin());
    if (names == 0) {
        f.log.rename("Church");
        f.log.rename("The church");
    }
    f.log.remove(other.machine, f.admin());

    MemberLog adas(f.store, ada, k_library);
    // Ada writes before she hears of either, or once she has.
    const bool knew = GENERATE(false, true);
    CAPTURE(knew);
    if (knew) {
        copy_member_entries(apart, f.store);
    }
    adas.rename("Ada's laptop");
    adas.set_size_limit(1000, f.admin());
    const auto moved = moving(ada);
    MemberLog(f.store, moved, k_library).move(ada.machine, 2);
    if (!knew) {
        copy_member_entries(apart, f.store);
    }

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(other.machine)->removed);
    CHECK(refused_for(m, other.machine, "apart from its computer's removal"));
    CHECK(m.size_limit == 1000);
    REQUIRE(m.find(moved.machine) != nullptr);
    CHECK_FALSE(m.find(moved.machine)->removed);
    CHECK(m.find(moved.machine)->name == "Ada's laptop");
    check_everywhere(f.store);
}

TEST_CASE("A removal by a computer that was made a viewer apart from it counts", "[sync][members]")
{
    Founded f;
    auto other = who(GENERATE(as<std::string>(), "ada", "laptop"));
    f.admit(other);
    CAPTURE(other.computer);
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / "sync");
    copy_member_entries(f.store, apart);
    MemberLog(apart, other, k_library).set_role("church", Role::Viewer, f.admin());
    // The church's entries are placed after the other's, or not.
    if (GENERATE(false, true)) {
        rename_often(f.store, f.church);
    }
    const bool knew = GENERATE(false, true);
    CAPTURE(knew);
    if (knew) {
        copy_member_entries(apart, f.store);
    }
    f.log.remove(other.machine, f.admin());
    copy_member_entries(apart, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(other.machine)->removed == !knew);
    CHECK(m.find("church")->role == (knew ? Role::Viewer : Role::Editor));
    CHECK(refused_for(m, "church", "a computer that may not") == knew);
    check_everywhere(f.store);
}

TEST_CASE("What a computer writes under a machine id it moved on from, not having the move, counts as it did",
          "[sync][members]")
{
    // Put back from a copy made before its move.
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    seventhslide::test::TempDir dir;
    FolderStore back(dir.path / "sync");
    copy_member_entries(f.store, back);
    const auto moved = moving(ada);
    MemberLog(f.store, moved, k_library).move(ada.machine, 0);
    MemberLog(back, ada, k_library).set_size_limit(1000, f.admin());
    copy_member_entries(back, f.store);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.size_limit == 1000);
    CHECK_FALSE(m.find(moved.machine)->removed);
    check_everywhere(f.store);
}

TEST_CASE("Each of two removals of a computer, made apart, ends its say", "[sync][members]")
{
    // Ben and Pew remove each other, and Zoe removes Ben, each apart.
    Founded f;
    auto ben = who("ben");
    auto pew = who("pew");
    auto zoe = who("zoe");
    for (auto* c : {&ben, &pew, &zoe}) {
        f.admit(*c);
    }
    std::vector<std::unique_ptr<seventhslide::test::TempDir>> dirs;
    std::vector<std::unique_ptr<FolderStore>> stores;
    const std::vector<std::pair<Identity, std::string>> removals{
        {ben, pew.machine}, {pew, ben.machine}, {zoe, ben.machine}};
    for (std::size_t i = 0; i < removals.size(); ++i) {
        dirs.push_back(std::make_unique<seventhslide::test::TempDir>());
        stores.push_back(std::make_unique<FolderStore>(dirs.back()->path / "sync"));
        copy_member_entries(f.store, *stores.back());
    }
    for (std::size_t i = 0; i < removals.size(); ++i) {
        MemberLog(*stores[i], removals[i].first, k_library).remove(removals[i].second, f.admin());
    }
    for (const auto& store : stores) {
        copy_member_entries(*store, f.store);
    }
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(ben.machine)->removed);
    CHECK_FALSE(m.find(pew.machine)->removed);
    CHECK_FALSE(refused_for(m, zoe.machine, ""));
    CHECK_FALSE(refused_for(m, pew.machine, ""));
    check_everywhere(f.store);
}

TEST_CASE("Of two removals by one computer that which its own remover had heard of counts, with its invite's "
          "withdrawal, and the other does not",
          "[sync][members]")
{
    // The church removes Ben, then Cal. Zoe hears of the first alone, as Cal may
    // see to, and removes the church.
    Founded f;
    auto ben = who("ben");
    auto cal = who("cal");
    auto zoe = who("zoe");
    for (auto* c : {&ben, &cal, &zoe}) {
        f.admit(*c);
    }
    f.log.remove(ben.machine, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore zoes(dir.path / "sync");
    copy_member_entries(f.store, zoes);
    f.log.remove(cal.machine, f.admin());
    MemberLog(zoes, zoe, k_library).remove("church", f.admin());
    copy_member_entries(zoes, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find("church")->removed);
    CHECK(m.find(ben.machine)->removed);
    CHECK(m.invites_withdrawn.contains(m.find(ben.machine)->invite));
    CHECK_FALSE(m.find(cal.machine)->removed);
    CHECK_FALSE(m.invites_withdrawn.contains(m.find(cal.machine)->invite));
    CHECK(refused_for(m, "church", "apart from its computer's removal"));
    check_everywhere(f.store);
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
    copy_member_entries(f.store, laptop_store);

    // The laptop changes the password; the church, apart, recovers with the
    // code.
    MemberLog(laptop_store, laptop, k_library).replace_admin("thorns and thistles", f.admin(), k_quick);
    const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    const auto recovered = f.log.replace_admin("roses of sharon", recovery, k_quick);
    copy_member_entries(laptop_store, f.store);
    copy_member_entries(f.store, laptop_store);

    for (auto* store : {&f.store, &laptop_store}) {
        const auto m = read_members(*store, k_library);
        INFO(describe(m));
        CHECK(*m.admin == recovered.admin.public_key());
        CHECK(refused_for(m, laptop.machine, "admin key replaced meanwhile"));
        CHECK(m.refused.size() == 1);
    }
}

namespace {

/// Computers that change the list apart from each other, their entries written
/// by hand: each as if its writer had seen who was on the list to begin with,
/// and what it says besides. An entry is placed after those of others when its
/// writer has said its name more often before.
struct Apart {
    using Entry = std::pair<std::string, std::int64_t>;

    Founded f;
    std::map<std::string, Identity> computers{{"church", f.church}};
    std::map<std::string, std::int64_t> to_begin_with;

    explicit Apart(const std::vector<std::string>& names, const std::set<std::string>& viewers = {})
    {
        for (const auto& name : names) {
            const auto computer = seventhslide::test::named(name);
            MemberLog(f.store, computer, k_library)
                .join(f.invited(viewers.contains(name) ? Role::Viewer : Role::Editor));
            computers.emplace(name, computer);
        }
        to_begin_with = last_entries(f.store);
    }
    [[nodiscard]] const std::string& id(const std::string& name) const { return computers.at(name).machine; }

    Entry writes(const std::string& name, const std::string& kind, json fields, const std::vector<Entry>& saw,
                 std::vector<std::pair<std::string_view, const SigningKey*>> signers)
    {
        const auto& by = computers.at(name);
        auto seen = to_begin_with;
        for (const auto& [machine, n] : saw) {
            seen[machine] = std::max(seen[machine], n);
        }
        seen.erase(by.machine);
        const auto have = entry_numbers(f.store, by.machine);
        const Entry out{by.machine, have.empty() ? 1 : have.back() + 1};
        write_entry(f.store, by, out.second, seen, kind, std::move(fields), std::move(signers));
        return out;
    }
    void says_its_name(const std::string& name, int times = 8)
    {
        for (int i = 0; i < times; ++i) {
            writes(name, "name", {{"name", name}}, {}, {});
        }
    }
    Entry leaves(const std::string& name, std::int64_t kept, const std::vector<Entry>& saw = {})
    {
        return writes(name, "leave", {{"files_kept", kept}}, saw, {});
    }
    /// ``name`` moves, and is ``name`` and a dash from then on.
    Entry moves(const std::string& name, std::int64_t kept = 0, const std::vector<Entry>& saw = {})
    {
        const auto from = id(name);
        const auto to = moving(computers.at(name));
        computers.emplace(name + "-", to);
        return writes(name + "-", "move",
                      {{"computer", {{"machine", to.machine}, {"key", to.key.public_key().base64()}, {"name", name}}},
                       {"from", from},
                       {"files_kept", kept}},
                      saw, {});
    }
    /// ``name`` joins again, and is ``name`` and a plus from then on, by an
    /// invite made for it, whose maker had seen ``seen`` and the founding, signed with
    /// ``key``; the first admin key for none.
    Entry joins_again(const std::string& name, std::map<std::string, std::int64_t> seen,
                      const std::vector<Entry>& saw = {}, const SigningKey* key = nullptr)
    {
        seen.try_emplace("church", 1);
        seventhslide::sync::Invite invite;
        invite.library = k_library;
        invite.role = Role::Editor;
        invite.expires = k_expires;
        invite.id = "again " + name;
        invite.seen = seventhslide::test::named_by_hand(f.store, seen);
        invite.founding = f.members().founding;
        const auto code = read_invite(seventhslide::sync::invite_code(invite, key != nullptr ? *key : f.admin()));
        const auto to = joining(computers.at(name), code);
        computers.emplace(name + "+", to);
        return writes(name + "+", "join", seventhslide::test::join_fields(to, code), saw,
                      {{seventhslide::sync::k_signed_as_invite, &*code.secret}});
    }
    /// An entry of ``name``'s, which others need not have seen, after so many
    /// that what comes after it is placed after all of theirs.
    Entry far_on(const std::string& name)
    {
        says_its_name(name, 20);
        return {id(name), entry_numbers(f.store, id(name)).back()};
    }
    /// Admin work, signed with ``key``; the first admin key for none.
    Entry admin(const std::string& name, const std::string& kind, json fields, const std::vector<Entry>& saw = {},
                const SigningKey* key = nullptr)
    {
        return writes(name, kind, std::move(fields), saw, {{k_signed_as_admin, key != nullptr ? key : &f.admin()}});
    }
    Entry removes(const std::string& name, const std::string& target,
                  const std::map<std::string, std::int64_t>& held = {}, const std::vector<Entry>& saw = {},
                  const SigningKey* key = nullptr)
    {
        return admin(name, "remove", {{"target", id(target)}, {"held", held}}, saw, key);
    }
    Entry makes(const std::string& name, const std::string& target, Role role,
                const std::map<std::string, std::int64_t>& held = {}, const std::vector<Entry>& saw = {})
    {
        json fields{{"target", id(target)}, {"role", seventhslide::sync::role_name(role)}};
        if (role == Role::Viewer) {
            fields["held"] = held;
        }
        return admin(name, "role", std::move(fields), saw);
    }
    /// The admin key for ``target``, a viewer.
    Entry hands(const std::string& name, const std::string& target, const std::vector<Entry>& saw = {})
    {
        return admin(name, "holds_key", {{"target", id(target)}, {"holds", true}}, saw);
    }
    /// A new password, or a new recovery code (``kind``).
    Entry gives(const std::string& name, const std::string& kind, const SigningKey& key,
                const std::vector<Entry>& saw = {}, const SigningKey* by = nullptr)
    {
        return admin(name, kind, {{kind, key.public_key().base64()}}, saw, by);
    }
    /// ``name`` uses the recovery code ``code``, giving the admin key ``fresh``
    /// and the code ``next``.
    Entry recovers(const std::string& name, const SigningKey& code, const SigningKey& fresh,
                   const std::vector<Entry>& saw = {}, const SigningKey& next = SigningKey::generate())
    {
        return writes(name, "admin",
                      {{"admin", fresh.public_key().base64()}, {"recovery", next.public_key().base64()}}, saw,
                      {{seventhslide::sync::k_signed_as_recovery, &code}});
    }

    /// The role ``name`` has on the list; none when it is not on it.
    [[nodiscard]] static std::optional<Role> role(const Members& list, const Identity& computer)
    {
        const auto* member = list.find(computer.machine);
        return member != nullptr && !member->removed ? std::optional(member->role) : std::nullopt;
    }
    [[nodiscard]] std::optional<Role> role(const std::string& name)
    {
        return role(f.members(), computers.at(name));
    }
    /// Whether ``name``'s computer is on the list, under any machine id.
    [[nodiscard]] bool on_list(const std::string& name)
    {
        return !f.members().on_list(computers.at(name).key.public_key()).empty();
    }
    [[nodiscard]] bool counts(const Entry& entry)
    {
        return std::ranges::none_of(f.members().refused, [&](const Members::Refused& r) {
            return r.entry.machine == entry.first && r.entry.sequence == entry.second;
        });
    }
};

}  // namespace

TEST_CASE("A computer removed or made a viewer stays so, its files counting as the admin's computer had them, whatever "
          "it writes as if before",
          "[sync][members]")
{
    // Its id comes before the admin's computer's, or after it.
    const auto name = GENERATE(as<std::string>(), "ada", "zoe");
    const auto removed = GENERATE(true, false);
    const auto by_code = GENERATE(as<std::string>(), "leave", "move", "move and leave", "leave as moved");
    CAPTURE(name, removed, by_code);
    Apart a({name});
    a.says_its_name("church");
    const std::map<std::string, std::int64_t> held{{"church", 1}, {a.id(name), 5}};
    const auto change = removed ? a.removes("church", name, held) : a.makes("church", name, Role::Viewer, held);

    std::vector<Apart::Entry> move;
    if (by_code != "leave") {
        move.push_back(a.moves(name, 1000));
    }
    if (by_code == "leave as moved") {
        a.leaves(name + "-", 1000);
    } else if (by_code != "move") {
        a.leaves(name, 1000, move);
    }

    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(change));
    std::int64_t files = 0;
    for (const auto& [machine, member] : m.members) {
        if (machine != "church") {
            CHECK((member.removed || (!removed && member.role == Role::Viewer)));
            files += m.counted(machine);
        }
    }
    CHECK(files == 5);
    check_everywhere(a.f.store);
}

TEST_CASE("The recovery code wins over whatever was done apart from it with the password it ends", "[sync][members]")
{
    const auto other = GENERATE(as<std::string>(), "ben", "laptop");
    CAPTURE(other);
    Apart a({other, "zoe"});
    const auto code = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto theirs = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    auto by = std::string("church");
    std::optional<Apart::Entry> use;

    SECTION("a removal of the computer that uses it, then a new password")
    {
        a.removes(other, "church");
        a.gives(other, "admin", theirs);
        a.says_its_name("church");
        use = a.recovers("church", code, fresh);
    }
    SECTION("a new code, then a new password")
    {
        a.gives(other, "recovery", SigningKey::generate());
        a.gives(other, "admin", theirs);
        a.says_its_name("church");
        use = a.recovers("church", code, fresh);
    }
    SECTION("a new password as if before the join of the computer that uses it")
    {
        a.to_begin_with = {{"church", 1}};
        a.gives(other, "admin", theirs);
        a.to_begin_with = last_entries(a.f.store);
        by = "zoe";
        a.to_begin_with.erase(a.id(other));
        use = a.recovers("zoe", code, fresh);
    }
    SECTION("a new password as if before the code was made")
    {
        const auto made = SigningKey::generate();
        a.says_its_name("church");
        a.gives("church", "recovery", made);
        use = a.recovers("church", made, fresh);
        a.gives(other, "admin", theirs);
    }
    SECTION("a new code signed with a password given after it was used")
    {
        use = a.recovers("church", code, fresh);
        a.says_its_name(other);
        const auto password = a.gives(other, "admin", theirs);
        a.gives(other, "recovery", SigningKey::generate(), {password}, &theirs);
    }
    SECTION("the codes and the password it gives, given by others as if before")
    {
        const auto made = SigningKey::generate();
        a.says_its_name("church");
        a.gives("church", "recovery", made);
        use = a.recovers("church", made, fresh);
        a.gives(other, "recovery", made);
        a.gives(other, "admin", fresh);
        a.removes(other, "church");
    }

    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(*use));
    CHECK(m.admin == fresh.public_key());
    CHECK(a.role(by) == Role::Editor);
    check_everywhere(a.f.store);
}

TEST_CASE("Of two uses of a recovery code made apart, that of a sure one wins, else the one of the lower machine id",
          "[sync][members]")
{
    // Its machine id comes before the church's, or after it.
    const auto other = GENERATE(as<std::string>(), "ben", "laptop");
    const auto church_later = GENERATE(true, false);
    CAPTURE(other, church_later);
    Apart a({other, "zoe"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto own = SigningKey::generate();
    const auto theirs = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    const auto theirs_used = [&] {
        const auto given = a.gives(other, "recovery", own);
        a.removes(other, "church");
        a.recovers(other, own, theirs, {given});
    };
    if (church_later) {
        a.says_its_name("church");
    }
    bool church_wins = true;

    SECTION("the founding's code wins over one given with the password")
    {
        a.recovers("church", founding, fresh);
        theirs_used();
    }
    SECTION("so does one given by a use of the founding's")
    {
        const auto next = SigningKey::generate();
        a.recovers("church", founding, SigningKey::generate(), {}, next);
        a.recovers("church", next, fresh);
        theirs_used();
    }
    SECTION("of two given with the password, the one used under the lower machine id")
    {
        const auto made = SigningKey::generate();
        a.gives("church", "recovery", made);
        a.recovers("church", made, fresh);
        theirs_used();
        church_wins = a.id("church") < a.id(other);
    }

    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.admin == (church_wins ? fresh : theirs).public_key());
    CHECK((a.role("church") == Role::Editor) == church_wins);
    check_everywhere(a.f.store);
}

TEST_CASE("A use of the founding's recovery code wins over one of a code given with the password, though its writer "
          "had heard of that",
          "[sync][members]")
{
    // Its machine id comes before the church's, or after it.
    const auto me = GENERATE(as<std::string>(), "ada", "zoe");
    const auto password_first = GENERATE(true, false);
    CAPTURE(me, password_first);
    Apart a({me});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto own = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    if (password_first) {
        a.gives("church", "admin", SigningKey::generate());
    }
    const auto given = a.gives(me, "recovery", own);
    REQUIRE(a.counts(given) != password_first);
    const auto use =
        a.recovers("church", founding, fresh, password_first ? std::vector{given} : std::vector<Apart::Entry>{});
    a.removes("church", me, {}, {given}, &fresh);
    REQUIRE_FALSE(a.on_list(me));

    const auto theirs = a.recovers(me, own, SigningKey::generate());
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(use));
    CHECK_FALSE(a.counts(theirs));
    CHECK(m.admin == fresh.public_key());
    CHECK_FALSE(a.on_list(me));
    check_everywhere(a.f.store);
}

TEST_CASE("A recovery code that a use of the founding's gave is no less for being named by whoever knows an old "
          "password",
          "[sync][members]")
{
    // One that moves to a machine id before the church's.
    std::string pia = "pia";
    while (moving(seventhslide::test::named(pia)).machine > "church") {
        pia += "a";
    }
    Apart a({pia});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto next = SigningKey::generate();
    const auto told = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    const auto own = SigningKey::generate();
    a.says_its_name("church", 3);
    const auto first = a.recovers("church", founding, told, {}, next);
    const auto copy = a.gives(pia, "recovery", next);
    const auto use = a.recovers("church", next, fresh, {copy});
    a.removes("church", pia, {}, {copy}, &fresh);
    REQUIRE(a.counts(use));

    a.moves(pia, 1000, {first});
    a.gives(pia + "-", "recovery", own, {first}, &told);
    const auto theirs = a.recovers(pia + "-", own, SigningKey::generate(), {first});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(use));
    CHECK_FALSE(a.counts(theirs));
    CHECK(m.admin == fresh.public_key());
    CHECK_FALSE(a.on_list(pia));
    check_everywhere(a.f.store);
}

TEST_CASE("A use of a recovery code that does not count keeps no later one from counting", "[sync][members]")
{
    const auto ada = GENERATE(as<std::string>(), "ada", "zoe");
    CAPTURE(ada);
    Apart a({ada, "pew"}, {ada});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto own = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    // As if before pew joined, whose invite was signed with the password.
    const auto all = std::exchange(a.to_begin_with, {{"church", 1}});
    a.gives(ada, "recovery", own);
    const auto theirs = a.recovers(ada, own, SigningKey::generate());
    a.to_begin_with = all;
    const auto use = a.recovers("pew", founding, fresh, {theirs});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(use));
    CHECK(refused_for(m, a.id(ada), "written by a computer that may not"));
    CHECK(m.admin == fresh.public_key());
    CHECK(a.on_list("pew"));
    check_everywhere(a.f.store);
}

TEST_CASE("A use of a recovery code that does not count cancels nothing",
          "[sync][members]")
{
    const bool used = GENERATE(true, false);
    CAPTURE(used);

    SECTION("not the removal of whoever used it, by one whose join that one's password would cancel")
    {
        Apart a({"ben", "zoe"});
        const auto own = SigningKey::generate();
        const auto all = std::exchange(a.to_begin_with, {{"church", a.to_begin_with.at("church")}});
        const auto password = a.gives("zoe", "admin", SigningKey::generate());
        CHECK_FALSE(a.counts(a.gives("zoe", "recovery", own)));
        if (used) {
            a.recovers("zoe", own, SigningKey::generate());
        }
        a.to_begin_with = all;
        const auto removal = a.removes("ben", "zoe");
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK(a.counts(removal));
        CHECK_FALSE(a.counts(password));
        CHECK(m.admin == a.f.admin().public_key());
        CHECK(a.on_list("ben"));
        CHECK_FALSE(a.on_list("zoe"));
        check_everywhere(a.f.store);
    }
    SECTION("not a password and what is signed with it")
    {
        Apart a({"ann", "ben", "cid", "vic"}, {"vic"});
        const auto fresh = SigningKey::generate();
        const auto own = SigningKey::generate();
        const auto viewer = a.makes("ann", "cid", Role::Viewer);
        const auto password = a.gives("ben", "admin", fresh);
        const auto by_cid = a.removes("cid", "ben", {}, {viewer});
        const auto of_cid = a.removes("church", "cid", {}, {password}, &fresh);
        a.gives("vic", "recovery", own);
        if (used) {
            a.recovers("vic", own, SigningKey::generate(), {viewer, password, by_cid});
        }
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK(a.counts(password));
        CHECK(a.counts(of_cid));
        CHECK(m.admin == fresh.public_key());
        CHECK_FALSE(a.on_list("cid"));
        check_everywhere(a.f.store);
    }
    SECTION("not another use of the same code")
    {
        // Ada is a viewer. Both know the code from paper.
        Apart a({"ada", "zoe"}, {"ada"});
        const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
        const auto fresh = SigningKey::generate();
        if (used) {
            a.recovers("ada", founding, SigningKey::generate());
        }
        const auto use = a.recovers("zoe", founding, fresh);
        INFO(describe(a.f.members()));
        CHECK(a.counts(use));
        CHECK(a.f.members().admin == fresh.public_key());
        check_everywhere(a.f.store);
    }
}

TEST_CASE("What a use of the recovery code comes to is not up to what is written as if before it", "[sync][members]")
{
    // The user had seen ada's password, ben's, signed with the one before though he
    // had seen hers, and the church's removal of ada.
    const auto user = GENERATE(as<std::string>(), "ada", "ben");
    const auto of_the_church = GENERATE(true, false);
    CAPTURE(user, of_the_church);
    Apart a({"ada", "ben"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto by_ben = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    const auto password = a.gives("ada", "admin", SigningKey::generate());
    const auto last = a.gives("ben", "admin", by_ben, {password});
    const auto removal = a.removes("church", "ada");
    const auto use = a.recovers(user, founding, fresh, {last, removal});
    const auto other = user == "ada" ? "ben" : "ada";
    a.removes(user, other, {}, {last, removal}, &fresh);
    const auto counted = a.counts(use);
    CHECK(counted == (user == "ben"));  // ada had heard that she was removed
    const auto before = a.f.members();
    INFO(describe(before));

    a.removes(other, of_the_church ? "church" : user);
    a.removes(other, user, {}, {}, &by_ben);
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(use) == counted);
    if (counted) {
        CHECK(m.admin == fresh.public_key());
        CHECK(a.on_list(user));
        CHECK_FALSE(a.on_list(other));
    }
    check_everywhere(a.f.store);
}

TEST_CASE("What a use of the recovery code comes to is not up to what is written after it", "[sync][members]")
{
    // Dan is an editor by zoe's password. Changes that others make later, some of
    // which cancel each other, have neither refused.
    Apart a({"ada", "ann", "ben", "cid", "dan", "zoe"}, {"dan"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto by_zoe = SigningKey::generate();
    const auto by_dan = SigningKey::generate();
    const auto move = a.moves("ada");
    const auto of_zoe = a.removes("ada-", "zoe", {}, {move});
    const auto of_ada = a.removes("church", "ada");
    const auto password = a.gives("zoe", "admin", by_zoe);
    a.removes("zoe", "ada", {}, {}, &by_zoe);
    const auto editor =
        a.admin("zoe", "role", {{"target", a.id("dan")}, {"role", "editor"}}, {of_zoe, of_ada}, &by_zoe);
    const auto use = a.recovers("dan", founding, by_dan, {editor});
    CHECK(a.counts(use));

    const auto viewer = a.admin("ann", "role", {{"target", a.id("cid")}, {"role", "viewer"}, {"held", json::object()}},
                                {use}, &by_dan);
    a.gives("ben", "admin", SigningKey::generate(), {use}, &by_dan);
    a.removes("cid", "ben", {}, {viewer}, &by_dan);
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(password));
    CHECK(a.counts(editor));
    CHECK(a.counts(use));
    CHECK(a.role("dan") == Role::Editor);
    check_everywhere(a.f.store);
}

TEST_CASE("Work about a machine id nobody has yet does not count once a computer moves to it", "[sync][members]")
{
    Apart a({"ada", "yan", "zoe"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto fresh = SigningKey::generate();
    const auto next_of_zoe = moving(a.computers.at("zoe")).machine;

    SECTION("by whoever has two computers and the password, one of which moves")
    {
        const auto early = a.admin("zoe", "remove", {{"target", next_of_zoe}, {"held", json::object()}});
        const auto of_yan = a.removes("zoe", "yan");
        const auto by_yan = a.makes("yan", "church", Role::Viewer);
        const auto use = a.recovers("church", founding, fresh, {of_yan, by_yan});
        a.removes("church", "zoe", {}, {of_yan, by_yan}, &fresh);
        a.removes("church", "yan", {}, {of_yan, by_yan}, &fresh);
        REQUIRE(a.counts(use));
        a.moves("zoe");
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(early));
        CHECK(a.counts(use));
        CHECK(a.role("church") == Role::Editor);
        CHECK_FALSE(a.on_list("yan"));
        CHECK_FALSE(a.on_list("zoe"));
        CHECK(m.admin == fresh.public_key());
    }
    SECTION("by a computer removed, before the one that used the code moves")
    {
        const auto early =
            a.admin("ada", "role", {{"target", next_of_zoe}, {"role", "viewer"}, {"held", json::object()}});
        const auto use = a.recovers("zoe", founding, fresh, {early});
        const auto removal = a.removes("zoe", "ada", {}, {early}, &fresh);
        a.moves("zoe", 0, {removal});
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(early));
        CHECK(a.counts(use));
        CHECK(a.counts(removal));
        CHECK(a.role("zoe-") == Role::Editor);
        CHECK_FALSE(a.on_list("ada"));
        CHECK(m.admin == fresh.public_key());
    }
    check_everywhere(a.f.store);
}

TEST_CASE("A move from a machine id its writer had not seen come in adds no computer", "[sync][members]")
{
    Apart a({"ben"});
    const auto first = a.moves("ben");
    const auto second = a.moves("ben-");
    a.removes("ben--", "ben");
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(first));
    CHECK(refused_for(m, second.first, "not this computer's"));
    CHECK(a.role("ben-") == Role::Editor);
    CHECK(m.find(second.first) == nullptr);
    check_everywhere(a.f.store);
}

TEST_CASE("A removal and a new password made apart both count", "[sync][members]")
{
    // The one who gives the password had been about to be removed, or somebody else.
    const auto ada = GENERATE(as<std::string>(), "ada", "zoe");
    const auto removed = GENERATE(as<std::string>(), "cid", "pew");
    CAPTURE(ada, removed);
    Apart a({ada, "ben", "cid", "pew"});
    const auto fresh = SigningKey::generate();
    const auto removal = a.removes(ada, removed);
    const auto password = a.gives("ben", "admin", fresh);
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(removal));
    CHECK(a.counts(password));
    CHECK_FALSE(a.on_list(removed));
    CHECK(m.admin == fresh.public_key());
    // So a removal made with an old password as if before counts, but not once the
    // recovery code was used.
    CHECK(a.counts(a.removes("pew", "cid")) == (removed == "cid"));
    check_everywhere(a.f.store);
}

TEST_CASE("Of new passwords made apart the one from the lower machine id counts, whoever gives another on top of the "
          "others",
          "[sync][members]")
{
    Apart a({"ada", "zoe"});
    std::vector<std::string> by{"ada", "zoe"};
    std::ranges::sort(by, {}, [&](const std::string& name) { return a.id(name); });
    const auto fresh = SigningKey::generate();
    const auto theirs = SigningKey::generate();
    const auto next = SigningKey::generate();
    const auto password = a.gives(by[0], "admin", fresh);
    const auto lost = a.gives(by[1], "admin", theirs);
    const auto on_top = a.gives(by[1], "admin", next, {}, &theirs);
    SECTION("neither removed")
    {
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK(a.counts(password));
        CHECK_FALSE(a.counts(lost));
        CHECK_FALSE(a.counts(on_top));
        CHECK(m.admin == fresh.public_key());
    }
    SECTION("the one that would count from a computer removed apart from it")
    {
        a.removes("church", by[0]);
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(password));
        CHECK(a.counts(lost));
        CHECK(a.counts(on_top));
        CHECK(m.admin == next.public_key());
    }
    check_everywhere(a.f.store);
}

TEST_CASE("A new recovery code signed with an earlier password ends nothing made apart from it", "[sync][members]")
{
    const auto me = GENERATE(as<std::string>(), "abe", "zoe");
    CAPTURE(me);
    Apart a({me});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto fresh = SigningKey::generate();
    a.gives("church", "admin", fresh);
    const auto code = a.gives(me, "recovery", SigningKey::generate());
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK_FALSE(a.counts(code));
    CHECK(m.admin == fresh.public_key());
    CHECK(m.recovery == founding.public_key());
    CHECK(m.recovery_sure);
    check_everywhere(a.f.store);
}

TEST_CASE("Whoever is removed after the recovery code was used withdraws no invite as if before", "[sync][members]")
{
    const auto me = GENERATE(as<std::string>(), "abe", "xan");
    CAPTURE(me);
    Apart a({me, "ada"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto fresh = SigningKey::generate();
    a.recovers("church", founding, fresh);
    a.removes("church", me, {}, {}, &fresh);
    a.to_begin_with.erase(a.id("ada"));
    const auto withdrawal = a.admin(me, "withdraw", {{"invite", a.f.members().find(a.id("ada"))->invite}});
    INFO(describe(a.f.members()));
    CHECK_FALSE(a.counts(withdrawal));
    CHECK(a.on_list("ada"));
    check_everywhere(a.f.store);
}

TEST_CASE("Of removals that cancel each other in a ring the weakest is refused, unless another removal decides",
          "[sync][members]")
{
    const auto from_outside = GENERATE(false, true);
    CAPTURE(from_outside);
    Apart a({"ann", "ben", "cid", "zoe"});
    std::vector<std::string> ring{"ann", "ben", "cid"};
    std::ranges::sort(ring, {}, [&](const std::string& name) { return a.id(name); });
    const auto turns = GENERATE(false, true);
    if (turns) {
        std::swap(ring[1], ring[2]);
    }
    std::map<std::string, Apart::Entry> removals;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        removals.emplace(ring[i], a.removes(ring[i], ring[(i + 1) % ring.size()]));
    }
    if (from_outside) {
        // The first is removed: the second stands, and the third is off by it.
        a.removes("zoe", ring[0]);
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(removals.at(ring[0])));
        CHECK(a.counts(removals.at(ring[1])));
        CHECK_FALSE(a.counts(removals.at(ring[2])));
        CHECK_FALSE(refused_for(m, a.id(ring[2]), "in a ring"));
        CHECK(a.on_list(ring[1]));
    } else {
        // Without the weakest the one it would cancel stands, and cancels the third.
        const auto weakest = turns ? std::size_t{1} : std::size_t{2};
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK(refused_for(m, a.id(ring[weakest]), "removals that cancel each other in a ring"));
        CHECK(a.counts(removals.at(ring[(weakest + 1) % 3])));
        CHECK_FALSE(a.counts(removals.at(ring[(weakest + 2) % 3])));
    }
    check_everywhere(a.f.store);
}

TEST_CASE("Of two removals that cancel each other only the weaker is refused for it, in a longer ring too",
          "[sync][members]")
{
    Apart a({"ann", "ben", "cid", "zoe"});
    std::vector<std::string> by_id{"ann", "ben", "cid", "zoe"};
    std::ranges::sort(by_id, {}, [&](const std::string& name) { return a.id(name); });
    const auto& first = by_id[0];
    const auto& second = by_id[1];
    const auto& third = by_id[2];
    const auto& last = by_id[3];
    // The first and the second remove each other. The third, who had heard the second,
    // removes the first as well; the last removes the third, and the first the last.
    const auto of_second = a.removes(first, second);
    const auto of_last = a.removes(first, last);
    const auto of_first = a.removes(second, first);
    const auto again = a.removes(third, first, {}, {of_first});
    const auto of_third = a.removes(last, third);
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(refused_for(m, a.id(last), "removals that cancel each other in a ring"));
    CHECK_FALSE(a.counts(of_third));
    CHECK(a.counts(again));
    CHECK_FALSE(a.counts(of_second));
    CHECK_FALSE(a.counts(of_last));
    // Nothing that counts cancels it.
    CHECK(a.counts(of_first));
    check_everywhere(a.f.store);
}

TEST_CASE("A removal by an admin who had seen every other counts and changes nothing else, whatever rings those "
          "were in",
          "[sync][members]")
{
    // Who removes whom, having seen which of those before besides their own.
    struct Removal {
        std::string by;
        std::string target;
        std::vector<std::size_t> saw;
    };
    const std::vector<std::vector<Removal>> histories{
        // Were it to cancel dan's removal of ben, which it had seen, one ring would become another.
        {{"dan", "ada", {}}, {"cid", "dan", {}}, {"ben", "cid", {}}, {"ada", "ben", {2}}, {"dan", "ben", {}},
         {"ben", "dan", {0, 1, 2, 3, 4}}},
        // Were a ring looked for from it, it being the strongest, another would be broken first.
        {{"eve", "dan", {}}, {"ben", "ada", {}}, {"ben", "eve", {}}, {"eve", "cid", {}}, {"dan", "ben", {}},
         {"ben", "eve", {0}}, {"cid", "ben", {1, 2}}, {"ada", "eve", {0, 1, 2, 3, 4, 5, 6}}},
        // The same, where it would be refused itself.
        {{"eve", "gus", {}}, {"eve", "fay", {}}, {"cid", "eve", {0}}, {"dan", "ada", {}}, {"gus", "dan", {}},
         {"fay", "cid", {}}, {"dan", "eve", {}}, {"fay", "eve", {}}, {"ada", "ben", {0, 1, 2, 3, 4, 5, 6, 7}}}};
    const auto nth = GENERATE(as<std::size_t>(), 0, 1, 2);
    CAPTURE(nth);
    const std::vector<std::string> names{"ada", "ben", "cid", "dan", "eve", "fay", "gus"};
    Apart a(names);
    REQUIRE(std::ranges::is_sorted(names, {}, [&](const std::string& name) { return a.id(name); }));
    std::vector<Apart::Entry> entries;
    std::vector<bool> counted;
    for (const auto& removal : histories[nth]) {
        counted.clear();
        for (const auto& entry : entries) {
            counted.push_back(a.counts(entry));
        }
        std::vector<Apart::Entry> saw;
        for (const auto i : removal.saw) {
            saw.push_back(entries[i]);
        }
        entries.push_back(a.removes(removal.by, removal.target, {}, saw));
    }
    INFO(describe(a.f.members()));
    CHECK(a.counts(entries.back()));
    CHECK(a.on_list(histories[nth].back().by));
    CHECK_FALSE(a.on_list(histories[nth].back().target));
    for (std::size_t i = 0; i < counted.size(); ++i) {
        CAPTURE(i);
        CHECK(a.counts(entries[i]) == counted[i]);
    }
    check_everywhere(a.f.store);
}

TEST_CASE("A removal cancels no removal that its writer had seen, and is cancelled by one that comes to count",
          "[sync][members]")
{
    const auto target = GENERATE(as<std::string>(), "ada", "zoe");
    CAPTURE(target);
    Apart a({"ada", "ben", "cid", "dan", "zoe"});
    REQUIRE(a.id("ada") < a.id("dan"));
    const auto by_dan = a.removes("dan", target);
    const auto of_dan = a.removes("cid", "dan");
    CHECK_FALSE(a.counts(by_dan));
    const auto by_ada = a.removes("ada", "dan", {}, {by_dan, of_dan});
    CHECK(a.counts(by_ada));
    CHECK_FALSE(a.counts(by_dan));
    a.removes("ben", "cid");
    INFO(describe(a.f.members()));
    CHECK_FALSE(a.counts(of_dan));
    CHECK(a.counts(by_dan));
    CHECK_FALSE(a.on_list(target));
    CHECK(a.counts(by_ada) == (target != "ada"));
    CHECK(a.on_list("dan") == (target == "ada"));
    check_everywhere(a.f.store);
}

TEST_CASE("A recovery code is as sure as what its user had seen give it", "[sync][members]")
{
    Apart a({"ada", "ben"});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto code = SigningKey::generate();
    // Of two alike the lower machine id's would count.
    const std::string low = a.id("ada") < a.id("ben") ? "ada" : "ben";
    const std::string high = low == "ada" ? "ben" : "ada";
    const auto use = a.recovers(high, founding, SigningKey::generate(), {}, code);
    const auto named = a.gives("church", "recovery", code);
    const auto other = a.recovers(low, code, SigningKey::generate(), {named});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(use));
    CHECK_FALSE(a.counts(other));
    CHECK(m.recovery == code.public_key());
    CHECK(m.recovery_sure);
    check_everywhere(a.f.store);
}

TEST_CASE("A sure recovery code stays sure though another says that they gave it", "[sync][members]")
{
    // Its machine id comes before the church's, or after it.
    const auto other = GENERATE(as<std::string>(), "ben", "laptop");
    CAPTURE(other);
    Apart a({other});
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto own = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    const auto said = a.gives(other, "recovery", founding);
    CHECK(a.f.members().recovery_sure);
    const auto use = a.recovers("church", founding, fresh, {said});
    const auto given = a.gives(other, "recovery", own);
    const auto theirs = a.recovers(other, own, SigningKey::generate(), {given});
    CHECK(a.counts(use));
    CHECK_FALSE(a.counts(theirs));
    CHECK(a.f.members().admin == fresh.public_key());
    CHECK(a.f.members().recovery_sure);
    check_everywhere(a.f.store);
}

TEST_CASE("A recovery code given by a use of a sure one is sure, whether that use counts by itself or not",
          "[sync][members]")
{
    Apart a({"ada", "ben", "cid"});
    std::vector<std::string> by_id{"ada", "ben", "cid"};
    std::ranges::sort(by_id, {}, [&](const std::string& name) { return a.id(name); });
    const auto founding = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto code = SigningKey::generate();
    // Without the first's use the second's stands, and cancels the third's.
    const auto second = a.recovers(by_id[1], founding, SigningKey::generate());
    const auto third = a.recovers(by_id[2], founding, SigningKey::generate(), {}, code);
    CHECK(a.counts(second));
    CHECK_FALSE(a.counts(third));
    const auto first = a.recovers(by_id[0], code, SigningKey::generate(), {third});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(first));
    CHECK(a.counts(third));
    CHECK_FALSE(a.counts(second));
    CHECK(m.recovery_sure);
    check_everywhere(a.f.store);
}

TEST_CASE("An invite is used by a join that does not count too", "[sync][members]")
{
    Apart a({"ada"});
    const auto code = a.f.invited();
    const auto joins = [&](const std::string& name, const std::vector<Apart::Entry>& saw) {
        a.computers.emplace(name, joining(who(name), code));
        return a.writes(name, "join", seventhslide::test::join_fields(a.computers.at(name), code), saw,
                        {{seventhslide::sync::k_signed_as_invite, &*code.secret}});
    };
    const auto withdrawal = a.admin("ada", "withdraw", {{"invite", code.invite.id}});
    const auto first = joins("dan", {withdrawal});
    const auto removal = a.removes("church", "ada");
    joins("eve", {withdrawal, first, removal});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK_FALSE(a.counts(withdrawal));
    CHECK(refused_for(m, a.id("dan"), "its invite had been withdrawn"));
    CHECK(refused_for(m, a.id("eve"), "its invite had been used already"));
    CHECK_FALSE(a.on_list("eve"));
    check_everywhere(a.f.store);
}

TEST_CASE("What rests on an entry since cancelled counts all the same", "[sync][members]")
{
    Apart a({"ada", "ben", "cid", "dan"}, {"dan"});
    const auto fresh = SigningKey::generate();

    SECTION("a computer let in, and a new code, with the password of one removed apart from it")
    {
        const auto code = SigningKey::generate();
        const auto password = a.gives("ada", "admin", fresh);
        const auto given = a.gives("cid", "recovery", code, {password}, &fresh);
        const auto removal = a.removes("ben", "ada");
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(password));
        CHECK(a.counts(given));
        CHECK(a.counts(removal));
        CHECK(m.admin == a.f.admin().public_key());
        CHECK(m.recovery == code.public_key());
    }
    SECTION("a removal by a computer whose join a new password cancels")
    {
        a.joins_again("cid", {});
        const auto password = a.gives("ada", "admin", fresh);
        const auto removal = a.removes("cid+", "ben");
        INFO(describe(a.f.members()));
        CHECK(a.counts(password));
        CHECK(a.counts(removal));
        CHECK_FALSE(a.on_list("ben"));
        CHECK(a.f.members().find(a.id("cid+")) == nullptr);
    }
    SECTION("a removal by a viewer given the admin key by a computer removed apart from that")
    {
        const auto given = a.hands("ben", "dan");
        const auto removal = a.removes("dan", "church", {}, {given});
        a.removes("ada", "ben");
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK_FALSE(a.counts(given));
        CHECK(a.counts(removal));
        CHECK_FALSE(a.on_list("church"));
        CHECK_FALSE(m.find(a.id("dan"))->has_admin_key());
    }
    SECTION("a viewer made an editor by a computer whose invite was withdrawn")
    {
        a.joins_again("cid", {});
        a.makes("cid+", "dan", Role::Editor);
        a.admin("ada", "withdraw", {{"invite", "again cid"}});
        const auto m = a.f.members();
        INFO(describe(m));
        CHECK(a.role("dan") == Role::Editor);
        CHECK(m.counted(a.id("dan")) == seventhslide::sync::k_all_files);
    }
    check_everywhere(a.f.store);
}

TEST_CASE("A viewer given the admin key does no admin work once it had heard that it was made a viewer again",
          "[sync][members]")
{
    Apart a({"ada", "dan"}, {"dan"});
    const auto given = a.hands("church", "dan");
    const auto viewer = a.makes("church", "dan", Role::Viewer);
    const auto heard = GENERATE(true, false);
    CAPTURE(heard);
    const auto removal = a.removes("dan", "ada", {}, {heard ? viewer : given});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(removal) == !heard);
    CHECK(refused_for(m, a.id("dan"), "written by a computer that may not") == heard);
    CHECK(a.on_list("ada") == heard);
    check_everywhere(a.f.store);
}

TEST_CASE("What a computer made a viewer does as an admin does not count once it had heard, though that is cancelled",
          "[sync][members]")
{
    Apart a({"ann", "ben", "cid"});
    const auto fresh = SigningKey::generate();
    const auto viewer = a.makes("ann", "cid", Role::Viewer);
    const auto password = a.gives("ben", "admin", fresh);
    const auto removal = a.removes("cid", "ben", {}, {viewer});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK_FALSE(a.counts(viewer));
    CHECK(a.counts(password));
    CHECK(refused_for(m, removal.first, "written by a computer that may not"));
    CHECK(a.role("cid") == Role::Editor);
    CHECK(a.on_list("ben"));
    check_everywhere(a.f.store);
}

TEST_CASE("An entry about a computer whose join was cancelled is told as of no effect", "[sync][members]")
{
    Apart a({"ada", "ben"});
    const auto join = a.joins_again("ben", {});
    std::vector<Apart::Entry> about{a.hands("church", "ben+", {join}),
                                    a.makes("church", "ben+", Role::Viewer, {}, {join}),
                                    a.writes("ben+", "name", {{"name", "Ben"}}, {}, {}),
                                    a.writes("ben+", "addresses", {{"addresses", json::array()}}, {}, {}),
                                    a.moves("ben+", 0, {join}), a.leaves("ben+", 0)};
    const auto removal = a.removes("church", "ben+", {}, about);
    CHECK(a.f.members().refused.empty());

    a.admin("ada", "withdraw", {{"invite", "again ben"}});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK_FALSE(a.counts(join));
    for (const auto& entry : about) {
        CHECK_FALSE(a.counts(entry));
    }
    CHECK(std::ranges::count_if(m.refused, [](const Members::Refused& r) {
              return r.why.find("of no effect") != std::string::npos;
          }) == static_cast<std::ptrdiff_t>(about.size()));
    CHECK(a.counts(removal));
    CHECK(a.role("ben") == Role::Editor);
    check_everywhere(a.f.store);
}

TEST_CASE("As many files of a computer count as an admin had who knew it an editor, whatever says as if before that it "
          "is one",
          "[sync][members]")
{
    const auto removed = GENERATE(true, false);
    CAPTURE(removed);
    Apart a({"vic", "xan"}, {"vic"});
    const auto editor = a.makes("church", "vic", Role::Editor);
    const auto second = SigningKey::generate();
    a.gives("church", "admin", second);
    a.removes("church", "xan", {}, {}, &second);
    const std::map<std::string, std::int64_t> held{{"church", 1}, {a.id("vic"), 7}};
    if (removed) {
        a.removes("church", "vic", held, {}, &second);
    } else {
        a.admin("church", "role", {{"target", a.id("vic")}, {"role", "viewer"}, {"held", held}}, {}, &second);
    }
    REQUIRE(a.f.members().counted(a.id("vic")) == 7);
    CHECK_FALSE(a.counts(a.makes("xan", "vic", Role::Editor)));
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.counted(a.id("vic")) == 7);
    check_everywhere(a.f.store);
}

TEST_CASE("How many files of a computer count that may have been an editor before, only who knew it one says",
          "[sync][members]")
{
    const auto knew = GENERATE(true, false);
    CAPTURE(knew);
    Apart a({"ben", "vic", "xan", "zoe"}, {"vic"});
    const auto editor = a.makes("zoe", "vic", Role::Editor);
    a.removes("church", "xan");
    CHECK_FALSE(a.counts(a.makes("xan", "vic", Role::Editor)));
    a.says_its_name("ben");
    a.removes("ben", "vic", {{a.id("vic"), 7}}, knew ? std::vector{editor} : std::vector<Apart::Entry>{});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.counted(a.id("vic")) == (knew ? 7 : 0));
    check_everywhere(a.f.store);
}

TEST_CASE("What a writer had not seen does not say whether it held the admin key", "[sync][members]")
{
    // Ada makes vic an editor, which vic had not heard as it wrote.
    const auto heard = GENERATE(true, false);
    CAPTURE(heard);
    Apart a({"ada", "ben", "vic"}, {"vic"});
    const auto editor = a.makes("ada", "vic", Role::Editor);
    const auto none = a.admin("ben", "holds_key", {{"target", a.id("vic")}, {"holds", false}});
    const auto removal = a.removes("vic", "church", {}, heard ? std::vector{none, editor} : std::vector{none});
    INFO(describe(a.f.members()));
    CHECK(a.counts(removal) == heard);
    check_everywhere(a.f.store);
}

TEST_CASE("A viewer holds the admin key by what it had seen of who gave it, and who made it a viewer again",
          "[sync][members]")
{
    Apart a({"ada", "ben", "vic"}, {"vic"});
    const auto given = a.hands("ada", "vic");
    const auto again = a.makes("ben", "vic", Role::Viewer);
    const auto removes = [&](const std::vector<Apart::Entry>& saw) { return a.removes("vic", "church", {}, saw); };
    SECTION("having seen it given") { CHECK(a.counts(removes({given}))); }
    SECTION("having seen that it is a viewer") { CHECK_FALSE(a.counts(removes({again}))); }
    SECTION("having seen both") { CHECK_FALSE(a.counts(removes({given, again}))); }
    check_everywhere(a.f.store);
}

TEST_CASE("A computer that leaves is off the list, with a copy of its library that had not heard and moved on, whose "
          "work counts",
          "[sync][members]")
{
    const auto leaves_first = GENERATE(true, false);
    CAPTURE(leaves_first);
    Apart a({"ada", "zoe"});
    a.says_its_name(leaves_first ? "church" : "ada");
    // The copy finds that its id is in use, and moves on from it.
    const auto move = a.moves("ada", 3, {{"church", last_entries(a.f.store).at("church")}});
    a.leaves("ada", 5);
    a.makes("ada-", "zoe", Role::Viewer, {{a.id("zoe"), 7}}, {move});
    a.moves("ada-", 4, {move});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK(m.on_list(a.computers.at("ada").key.public_key()).empty());
    CHECK(m.counted(a.id("ada")) == 3);
    CHECK(m.counted(a.id("ada-")) == 0);
    CHECK(m.counted(a.id("ada--")) == 0);
    CHECK(m.turned_away(a.id("ada--")));
    CHECK(a.role("zoe") == Role::Viewer);
    CHECK(m.counted(a.id("zoe")) == 7);
    check_everywhere(a.f.store);
}

TEST_CASE("A computer that joined again is on the list under that machine id alone, also where the one it left had "
          "moved as if before",
          "[sync][members]")
{
    const auto move_first = GENERATE(true, false);
    const auto removed = GENERATE(true, false);
    // It had left first; or the new invite takes the one it had off the list.
    const auto left = GENERATE(true, false);
    CAPTURE(move_first, removed, left);
    Apart a({"ben", "zoe"});
    auto invite = a.f.invited();
    if (left) {
        a.leaves("zoe", 0);
        std::erase(invite.invite.seen, entry_digest(a.f.store, a.id("zoe"), 1));
        invite = read_invite(seventhslide::sync::invite_code(invite.invite, a.f.admin()));
    }
    auto again = a.computers.at("zoe");
    join(a.f.store, again, invite);
    if (removed) {
        a.f.log.remove(again.machine, a.f.admin());
    }
    // As if before all that; placed after it where it had seen so much of Ben's.
    a.says_its_name("ben", 20);
    const auto move = a.moves("zoe", 1000, {{a.id("ben"), move_first ? 1 : 21}});
    a.moves("zoe-", 0, {move});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK_FALSE(a.role("zoe"));
    CHECK_FALSE(a.role("zoe-"));
    CHECK_FALSE(a.role("zoe--"));
    CHECK(Apart::role(m, again).has_value() != removed);
    // Whoever is one of those hears that it is off the list. What it wrote
    // there counts as far as an editor built on it.
    seventhslide::sync::Vouches vouches(a.f.store);
    seventhslide::sync::FileLabel built;
    built.file = {"church", 1};
    for (const auto* name : {"zoe-", "zoe--"}) {
        CAPTURE(name);
        CHECK(m.turned_away(a.id(name)));
        REQUIRE(m.key_of(a.id(name)) != nullptr);
        CHECK(*m.key_of(a.id(name)) == again.key.public_key());
        CHECK_FALSE(Gate(m, &vouches).may_count(a.id(name), 1));
        built.seen[a.id(name)] = 1;
    }
    vouches.add(built);
    for (const auto* name : {"zoe-", "zoe--"}) {
        CAPTURE(name);
        CHECK(Gate(m, &vouches).may_count(a.id(name), 1));
        CHECK_FALSE(Gate(m, &vouches).may_count(a.id(name), 2));
    }
    check_everywhere(a.f.store);
}

TEST_CASE("A computer that left or was removed gets back on the list by no move from an id it had, as if before",
          "[sync][members]")
{
    // Its id comes before the others' or after them, and so does what it writes.
    const auto me = GENERATE(as<std::string>(), "ada", "zoe");
    const auto late = GENERATE(true, false);
    CAPTURE(me, late);
    Apart a({me, "kim"});
    std::vector<Apart::Entry> saw;
    if (late) {
        saw.push_back(a.far_on("kim"));
    }
    auto off = me + "-";  // from its start

    SECTION("it left")
    {
        a.leaves(me, 0);
        a.moves(me, 1000, saw);
        CHECK_FALSE(a.on_list(me));
    }
    SECTION("it joined again and was removed, and left the one it had as if before")
    {
        const auto join = a.joins_again(me, {{a.id(me), 1}});
        const auto removal = a.removes("church", me + "+", {}, {join});
        a.leaves(me, 1000, saw);
        saw.insert(saw.end(), {join, removal});
        a.moves(me, 1000, saw);
        CHECK_FALSE(a.on_list(me));
    }
    SECTION("it was on the list twice, left the one, and was removed or made a viewer as the other")
    {
        const auto removed = GENERATE(true, false);
        CAPTURE(removed);
        const auto move = a.moves(me);
        const auto join = a.joins_again(me, {}, {move});
        a.leaves(me + "-", 1000, saw);
        if (removed) {
            a.removes("church", me + "+", {}, {join});
        } else {
            a.makes("church", me + "+", Role::Viewer, {}, {join});
        }
        saw.push_back(join);
        a.moves(me + "-", 1000, saw);
        off = me + "--";
        CHECK_FALSE(a.role(me + "-"));
        CHECK_FALSE(a.role(off));
        CHECK(a.role(me + "+") == (removed ? std::nullopt : std::optional(Role::Viewer)));
    }
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.counted(a.id(off)) == 0);
    check_everywhere(a.f.store);
}

TEST_CASE("What a computer did as an admin holds, and what rests on it, though it leaves or joins again as if before",
          "[sync][members]")
{
    const auto me = GENERATE(as<std::string>(), "ada", "zoe");
    const auto late = GENERATE(true, false);
    CAPTURE(me, late);
    Apart a({"ben", me, "kim"}, {"kim"});
    std::vector<Apart::Entry> saw;
    if (late) {
        saw.push_back(a.far_on("kim"));
    }
    a.says_its_name(me, 4);
    const auto fresh = SigningKey::generate();
    auto by = me;

    SECTION("a removal")
    {
        const auto removal = a.removes(me, "ben");
        a.removes("church", me, {}, {removal});
        a.joins_again(me, {{a.id(me), 1}}, saw);
        CHECK_FALSE(a.on_list("ben"));
    }
    SECTION("a new password, under the id it joined by or one it moved to")
    {
        const auto moved = GENERATE(true, false);
        const auto seen = GENERATE(true, false);
        const auto leaves = GENERATE(true, false);
        CAPTURE(moved, seen, leaves);
        std::vector<Apart::Entry> before;
        if (moved) {
            before.push_back(a.moves(me));
            by = me + "-";
        }
        const auto password = a.gives(by, "admin", fresh, before);
        const auto removal = a.removes("church", by, {}, {password}, &fresh);
        if (leaves) {
            a.leaves(me, 1000, saw);
        } else {
            a.joins_again(me, seen ? std::map<std::string, std::int64_t>{{a.id(me), 1}}
                                   : std::map<std::string, std::int64_t>{}, saw);
        }
        CHECK(a.f.members().admin == fresh.public_key());
        CHECK(a.counts(removal));
        CHECK_FALSE(a.on_list(me));
    }
    SECTION("the size limit, with the admin key it was given as a viewer")
    {
        const auto given = a.hands("ben", "kim");
        const auto limit = a.admin("kim", "limit", {{"bytes", 7}}, {given});
        a.joins_again("kim", {{a.id("kim"), 1}});
        CHECK(a.counts(limit));
        CHECK(a.f.members().size_limit == 7);
    }
    SECTION("the size limit, as the id it moved to, which goes off the list with the one that left")
    {
        const auto move = a.moves(me);
        const auto limit = a.admin(me + "-", "limit", {{"bytes", 7}}, {move});
        a.leaves(me, 1000, saw);
        CHECK(a.counts(limit));
        CHECK(a.f.members().size_limit == 7);
        CHECK_FALSE(a.on_list(me));
    }
    INFO(describe(a.f.members()));
    check_everywhere(a.f.store);
}

TEST_CASE("A computer made a viewer, then removed, undoes neither by moving and leaving as if before",
          "[sync][members]")
{
    const auto admin = GENERATE(as<std::string>(), "ada", "zoe");
    const auto late = GENERATE(true, false);
    CAPTURE(admin, late);
    Apart a({admin, "kim"});
    std::vector<Apart::Entry> saw;
    if (late) {
        saw.push_back(a.far_on("kim"));
    }
    const auto fresh = SigningKey::generate();
    const auto viewer = a.makes(admin, "church", Role::Viewer);
    a.says_its_name("church", 1);
    const auto password = a.gives("church", "admin", fresh);
    const auto removal = a.removes(admin, "church", {}, {password}, &fresh);
    saw.push_back(a.moves("church", 1000, saw));
    a.leaves("church-", 1000, saw);
    saw.push_back(viewer);
    a.moves("church-", 1000, saw);
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.admin == fresh.public_key());
    CHECK(a.counts(removal));
    CHECK_FALSE(a.on_list("church"));
    check_everywhere(a.f.store);
}

TEST_CASE("Whoever had seen a computer removed changes nothing of it any more, nor does it under any machine id",
          "[sync][members]")
{
    const auto me = GENERATE(as<std::string>(), "ada", "zoe");
    CAPTURE(me);
    Apart a({"ben", "kim", me});
    const auto move = a.moves(me, 5);
    // Two removals made apart: of the id it has now, and of the one before.
    const std::map<std::string, std::int64_t> held{{a.id(me), 9}};
    const auto removal = a.removes("church", me + "-", held, {move});
    const auto other = a.removes("ben", me, held, {move});
    CHECK(a.counts(removal));
    CHECK(a.counts(other));

    const auto saw = GENERATE_COPY(removal, other);
    CHECK_FALSE(a.counts(a.makes("kim", me + "-", Role::Viewer, {}, {saw})));
    CHECK_FALSE(a.counts(a.writes(me, "name", {{"name", "x"}}, {saw}, {})));
    CHECK_FALSE(a.counts(a.writes(me + "-", "name", {{"name", "x"}}, {saw}, {})));
    CHECK(a.f.members().refused.size() == 3);
    CHECK(a.f.members().counted(a.id(me)) == 5);
    // Another removal ends what is ended already, and may have fewer of its files.
    CHECK(a.counts(a.removes("kim", me, {{a.id(me), 3}, {a.id(me + "-"), 0}}, {saw})));
    CHECK(a.f.members().counted(a.id(me)) == 3);
    CHECK_FALSE(a.on_list(me));
    check_everywhere(a.f.store);
}

TEST_CASE("Of a computer two admins removed apart, as many files count as the one with fewer had", "[sync][members]")
{
    const auto fewer = GENERATE(as<std::string>(), "ben", "church");
    CAPTURE(fewer);
    Apart a({"ben", "zoe", "kim"});
    a.removes("ben", "zoe", {{a.id("zoe"), fewer == "ben" ? 5 : 7}});
    a.removes("church", "zoe", {{a.id("zoe"), fewer == "ben" ? 7 : 5}});
    CHECK(a.f.members().counted(a.id("zoe")) == 5);
    check_everywhere(a.f.store);
}

TEST_CASE("Of a computer that left no more files count than any admin who removed it had, whatever it said",
          "[sync][members]")
{
    Apart a({"ada", "zoe"});
    const auto left = a.leaves("zoe", 7);
    CHECK(a.f.members().counted(a.id("zoe")) == 7);
    const auto removal = a.removes("ada", "zoe", {{a.id("zoe"), 2}}, {left});
    CHECK(a.counts(removal));
    CHECK(a.f.members().counted(a.id("zoe")) == 2);
    CHECK_FALSE(a.counts(a.writes("zoe", "name", {{"name", "x"}}, {removal}, {})));
    a.removes("ada", "zoe", {{a.id("zoe"), 3}}, {removal});
    CHECK(a.f.members().counted(a.id("zoe")) == 2);
    a.removes("church", "zoe", {{a.id("zoe"), 1}}, {removal});
    CHECK(a.f.members().counted(a.id("zoe")) == 1);
    check_everywhere(a.f.store);
}

TEST_CASE("Whoever knew the old password makes no more files of a computer count than the admin had who removes it "
          "once the recovery code was used, though its own removal was in force",
          "[sync][members]")
{
    const auto target = GENERATE(as<std::string>(), "xan", "yan");
    CAPTURE(target);
    Apart a({"xan", "yan"});
    constexpr std::int64_t many = std::int64_t{1} << 40;
    const auto code = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
    const auto fresh = SigningKey::generate();
    const auto theirs = a.removes("yan", target, {{a.id("xan"), many}, {a.id("yan"), many}});
    const auto use = a.recovers("church", code, fresh, {theirs});
    const std::map<std::string, std::int64_t> held{{"church", 1}, {a.id("xan"), 5}, {a.id("yan"), 5}};
    for (const auto* name : {"xan", "yan"}) {
        a.removes("church", name, held, {theirs, use}, &fresh);
    }
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    seventhslide::sync::Vouches vouches(a.f.store);
    for (const auto* name : {"xan", "yan"}) {
        seventhslide::sync::FileLabel label;
        label.file = {a.id(name), 1};
        label.seen = {{a.id(name == std::string("xan") ? "yan" : "xan"), many}};
        vouches.add(label);
    }
    for (const auto* name : {"xan", "yan"}) {
        CAPTURE(name);
        CHECK(m.counted(a.id(name)) == 5);
        CHECK_FALSE(m.may_have_written(a.id(name), 6));
        CHECK(vouches.up_to(a.id(name), m) <= 5);
    }
    check_everywhere(a.f.store);
}

TEST_CASE("An invite that an admin withdrew lets in nobody, though a password that admin had seen not count does",
          "[sync][members]")
{
    Apart a({"ada", "ben", "dan", "xan"});
    REQUIRE(a.id("ada") < a.id("ben"));
    const auto of_ada = SigningKey::generate();
    const auto password = a.gives("ada", "admin", of_ada);
    const auto by_ben = a.removes("ben", "ada");
    CHECK_FALSE(a.counts(password));
    // Dan removes xan, who has an invite signed with that password.
    const auto withdrawal = a.admin("dan", "withdraw", {{"invite", "again xan"}}, {password, by_ben});
    const auto removal = a.removes("dan", "xan", {}, {password, by_ben});
    a.removes("ada", "ben", {}, {}, &of_ada);
    CHECK_FALSE(a.counts(by_ben));
    CHECK(a.counts(password));
    CHECK(a.counts(removal));
    CHECK(a.counts(withdrawal));
    const auto join = a.joins_again("xan", {{a.id("xan"), 1}, password}, {password}, &of_ada);
    INFO(describe(a.f.members()));
    CHECK_FALSE(a.counts(join));
    CHECK_FALSE(a.on_list("xan"));
    check_everywhere(a.f.store);
}

TEST_CASE("An invite that an admin withdrew lets in nobody who says that they saw that admin removed",
          "[sync][members]")
{
    // Ben removes ada, not having heard of the withdrawal, and ada him, whose removal counts.
    const auto by_code = GENERATE(true, false);
    const auto removed_too = GENERATE(true, false);
    CAPTURE(by_code, removed_too);
    Apart a({"ada", "ben", "zoe"});
    std::vector<Apart::Entry> use;
    const auto fresh = SigningKey::generate();
    const auto* key = &a.f.admin();
    if (by_code) {
        const auto code = *seventhslide::sync::key_from_recovery_code(a.f.founded.recovery_code);
        use.push_back(a.recovers("church", code, fresh));
        key = &fresh;
    }
    const auto withdrawal = a.admin("ada", "withdraw", {{"invite", "again zoe"}}, use, key);
    const auto of_zoe = removed_too ? a.removes("ada", "zoe", {}, use, key) : withdrawal;
    const auto of_ada = a.removes("ben", "ada", {}, use, key);
    a.removes("ada", "ben", {}, use, key);
    CHECK(a.counts(withdrawal));
    CHECK_FALSE(a.counts(of_ada));

    auto saw = use;
    saw.insert(saw.end(), {of_zoe, of_ada});
    const auto join = a.joins_again("zoe", {{a.id("zoe"), 1}}, saw, key);
    CHECK_FALSE(a.counts(join));
    CHECK(a.on_list("zoe") == !removed_too);
    CHECK(a.role("zoe+") == std::nullopt);
    check_everywhere(a.f.store);
}

TEST_CASE("An invite lets nobody in once an admin withdrew it who had seen a join by it that did not count",
          "[sync][members]")
{
    Apart a({"ada", "ben", "zoe"});
    const auto fresh = SigningKey::generate();
    const auto of_zoe = a.removes("church", "zoe");
    const auto password = a.gives("ada", "admin", fresh);
    const auto join = a.joins_again("zoe", {});
    CHECK_FALSE(a.counts(join));
    const auto withdrawal = a.admin("church", "withdraw", {{"invite", "again zoe"}}, {password, join}, &fresh);
    // That new password is cancelled, for which alone the join did not count.
    a.removes("ben", "ada");
    CHECK_FALSE(a.counts(password));
    CHECK(a.counts(of_zoe));
    CHECK(a.counts(withdrawal));
    CHECK_FALSE(a.counts(join));
    CHECK_FALSE(a.on_list("zoe"));
    check_everywhere(a.f.store);
}

TEST_CASE("The password before a new one signs nothing for whoever says that they saw it changed by an admin removed",
          "[sync][members]")
{
    Apart a({"ada", "ben", "zoe"});
    const auto fresh = SigningKey::generate();
    const auto own = SigningKey::generate();
    const auto password = a.gives("ada", "admin", fresh);
    const auto of_ada = a.removes("ben", "ada");
    a.removes("ada", "ben", {}, {}, &fresh);
    CHECK(a.counts(password));
    CHECK_FALSE(a.counts(of_ada));

    CHECK_FALSE(a.counts(a.gives("zoe", "admin", own, {password, of_ada})));
    CHECK_FALSE(a.counts(a.gives("zoe", "recovery", own, {password, of_ada})));
    CHECK_FALSE(a.counts(a.admin("zoe", "limit", {{"bytes", 5000}}, {password, of_ada})));
    CHECK(a.f.members().admin == fresh.public_key());
    CHECK_FALSE(a.f.members().size_limit == 5000);
    check_everywhere(a.f.store);
}

TEST_CASE("Of two new passwords of one computer's that cancel each other the later counts", "[sync][members]")
{
    // Under the machine id it had, or a higher one that it moved to.
    const auto moved = GENERATE(false, true);
    CAPTURE(moved);
    Apart a({"ada", "ben", "cid"});
    const auto of_ada = SigningKey::generate();
    const auto first = SigningKey::generate();
    const auto second = SigningKey::generate();
    const auto theirs = a.gives("ada", "admin", of_ada);
    const auto earlier = a.gives("ben", "admin", first);
    CHECK(a.f.members().admin == of_ada.public_key());
    std::string ben = "ben";
    if (moved) {
        a.moves(ben, 0, {earlier, theirs});
        ben = "ben-";
        REQUIRE(a.id(ben) > a.id("ben"));
    }
    const auto later = a.gives(ben, "admin", second, {earlier, theirs}, &of_ada);
    CHECK(a.f.members().admin == second.public_key());
    // Ada's, for which alone the earlier did not count, is cancelled.
    a.removes("cid", "ada");
    CHECK_FALSE(a.counts(theirs));
    CHECK_FALSE(a.counts(earlier));
    CHECK(a.counts(later));
    CHECK(a.f.members().admin == second.public_key());
    check_everywhere(a.f.store);
}

TEST_CASE("No computer's changes get stronger by its moving on to a lower machine id", "[sync][members]")
{
    Apart a({"kim", "zoe"});
    const auto of_kim = SigningKey::generate();
    const auto move = a.moves("zoe");
    REQUIRE(a.id("zoe-") < a.id("kim"));
    const auto of_zoe = a.gives("zoe-", "admin", SigningKey::generate(), {move});
    CHECK(a.counts(a.gives("kim", "admin", of_kim)));
    CHECK_FALSE(a.counts(of_zoe));
    CHECK(a.f.members().admin == of_kim.public_key());
    check_everywhere(a.f.store);
}

TEST_CASE("A computer that joins again having seen a move of its own that did not count leaves that id on the list, "
          "should it come to count, only where its invite had not seen it",
          "[sync][members]")
{
    const auto invite_saw = GENERATE(true, false);
    CAPTURE(invite_saw);
    Apart a({"ada", "ben", "zoe"});
    const auto move = a.moves("zoe");
    const auto of_zoe = a.removes("ada", "zoe");
    CHECK_FALSE(a.counts(move));
    std::map<std::string, std::int64_t> seen{{a.id("zoe"), 1}};
    if (invite_saw) {
        seen.insert(move);
    }
    const auto join = a.joins_again("zoe", seen, {move, of_zoe});
    CHECK(a.counts(join));
    // That removal is cancelled, and the move counts.
    a.removes("ben", "ada");
    CHECK_FALSE(a.counts(of_zoe));
    CHECK(a.counts(move));
    CHECK(a.role("zoe") == std::nullopt);
    CHECK(a.role("zoe-").has_value() == !invite_saw);
    CHECK(a.role("zoe+") == Role::Editor);
    check_everywhere(a.f.store);
}

TEST_CASE("What a viewer writes as an admin does not count, though an admin made it an editor meanwhile",
          "[sync][members]")
{
    const auto ben = GENERATE(as<std::string>(), "ben", "zoe");
    CAPTURE(ben);
    Apart a({"kim", ben}, {ben});
    const auto editor = a.makes("kim", ben, Role::Editor);
    a.removes(ben, "church");
    a.removes(ben, "kim");
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(refused_for(m, a.id(ben), "written by a computer that may not"));
    CHECK(m.refused.size() == 2);
    CHECK(a.on_list("church"));
    CHECK(a.role(ben) == Role::Editor);
    CHECK(a.counts(a.removes(ben, "church", {}, {editor})));
    check_everywhere(a.f.store);
}

TEST_CASE("What a viewer writes as an admin does not count for being cancelled by what it would cancel",
          "[sync][members]")
{
    Apart a({"ada", "kim"}, {"ada"});
    a.removes("ada", "kim");
    const auto removal = a.removes("kim", "ada");
    const auto withdrawal = a.admin("kim", "withdraw", {{"invite", "one"}});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(refused_for(m, a.id("ada"), "written by a computer that may not"));
    CHECK(a.counts(removal));
    CHECK(a.counts(withdrawal));
    CHECK(a.on_list("kim"));
    check_everywhere(a.f.store);
}

TEST_CASE("A viewer made an editor just as it left counts no files for that", "[sync][members]")
{
    Apart a({"ada", "ben"}, {"ada"});
    a.leaves("ada", 1000);
    CHECK(a.counts(a.makes("ben", "ada", Role::Editor)));
    CHECK(a.f.members().counted(a.id("ada")) == 0);
    check_everywhere(a.f.store);
}

TEST_CASE("Which of changes that cancel each other count is not up to one they removed", "[sync][members]")
{
    const auto late = GENERATE(true, false);
    const auto attacked = GENERATE(true, false);
    CAPTURE(late, attacked);
    Apart a({"ben", "zoe", "kim"});
    std::vector<Apart::Entry> saw;
    if (late) {
        saw.push_back(a.far_on("kim"));
    }
    const auto second = SigningKey::generate();
    const auto third = SigningKey::generate();
    a.gives("church", "admin", SigningKey::generate());
    a.removes("ben", "church");
    a.gives("zoe", "admin", second);
    a.gives("zoe", "admin", third, {}, &second);
    a.removes("zoe", "church", {}, {}, &third);
    if (attacked) {
        saw.push_back(a.moves("church", 1000, saw));
        a.leaves("church-", 1000, saw);
    }
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.admin == third.public_key());
    CHECK_FALSE(a.on_list("church"));
    check_everywhere(a.f.store);
}

TEST_CASE("A new entry has seen what a computer never let on the list wrote, which decided what counts",
          "[sync][members]")
{
    const auto eve = GENERATE(as<std::string>(), "eve", "ada");
    const auto fay = GENERATE(as<std::string>(), "fay", "ben");
    CAPTURE(eve, fay);
    Apart a({eve, fay});
    a.removes(eve, "church");
    const auto move = a.moves("church");
    const std::vector passwords{a.f.admin(), SigningKey::generate(), SigningKey::generate()};
    a.gives("church-", "admin", passwords[1], {move});
    a.gives(fay, "admin", passwords[2]);
    const auto m = a.f.members();
    INFO(describe(m));
    const auto password =
        std::ranges::find_if(passwords, [&](const SigningKey& key) { return m.admin == key.public_key(); });
    REQUIRE(password != passwords.end());
    MemberLog log(a.f.store, a.computers.at(eve), k_library);
    const auto code = seventhslide::sync::key_from_recovery_code(log.replace_recovery(*password));
    const auto fresh = log.replace_admin("roses of sharon", *code, k_quick);
    CHECK(a.f.members().admin == fresh.admin.public_key());
    check_everywhere(a.f.store);
}

TEST_CASE("A use of a recovery code whose writer had not seen it given is refused", "[sync][members]")
{
    const auto me = GENERATE(as<std::string>(), "ada", "zoe");
    CAPTURE(me);
    Apart a({me});
    const auto code = SigningKey::generate();
    const auto fresh = SigningKey::generate();
    a.gives("church", "recovery", code);
    const bool used = GENERATE(true, false);
    CAPTURE(used);
    if (used) {
        CHECK(a.counts(a.recovers("church", code, fresh)));
        a.removes("church", me, {}, {}, &fresh);
    }
    a.says_its_name(me, 3);
    const auto theirs = a.recovers(me, code, SigningKey::generate());
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.admin == (used ? fresh : a.f.admin()).public_key());
    CHECK_FALSE(a.counts(theirs));
    CHECK(a.on_list(me) != used);
    check_everywhere(a.f.store);
}

TEST_CASE("Work signed with a password its writer had not seen given is refused, and so is a join by an invite that "
          "had not",
          "[sync][members]")
{
    Apart a({"ada", "ben"});
    const auto fresh = SigningKey::generate();
    const auto given = a.gives("ada", "admin", fresh);
    const auto heard = GENERATE(true, false);
    CAPTURE(heard);
    const auto saw = heard ? std::vector{given} : std::vector<Apart::Entry>{};
    a.says_its_name("ben");
    CHECK(a.counts(a.admin("ben", "limit", {{"bytes", 5}}, saw, &fresh)) == heard);

    seventhslide::sync::Invite invite;
    invite.library = k_library;
    invite.role = Role::Editor;
    invite.expires = k_expires;
    invite.id = "made by hand";
    auto seen = a.to_begin_with;
    if (heard) {
        seen[given.first] = given.second;
    }
    invite.seen = seventhslide::test::named_by_hand(a.f.store, seen);
    invite.founding = a.f.members().founding;
    auto cid = who("cid");
    join_by_hand(a.f.store, cid, read_invite(seventhslide::sync::invite_code(invite, fresh)));

    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.size_limit == (heard ? 5 : 0));
    CHECK((m.key_of(cid.machine) != nullptr) == heard);
    CHECK((Apart::role(m, cid) == Role::Editor) == heard);
    check_everywhere(a.f.store);
}

TEST_CASE("An id on the list beside the one its computer joined again by moves on as any", "[sync][members]")
{
    const auto move_first = GENERATE(true, false);
    CAPTURE(move_first);
    Apart a({"ben", "zoe"});
    auto invite = a.f.invited();
    std::erase(invite.invite.seen, entry_digest(a.f.store, a.id("zoe"), 1));
    invite = read_invite(seventhslide::sync::invite_code(invite.invite, a.f.admin()));
    auto again = a.computers.at("zoe");
    join(a.f.store, again, invite);
    a.says_its_name("ben", 20);
    a.moves("zoe", 3, {{a.id("ben"), move_first ? 1 : 21}});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK_FALSE(a.role("zoe"));
    CHECK(a.role("zoe-") == Role::Editor);
    CHECK(Apart::role(m, again) == Role::Editor);
    CHECK(m.on_list(again.key.public_key()).size() == 2);
    check_everywhere(a.f.store);
}

TEST_CASE("What a computer writes under a machine id it knew to be off the list does not count", "[sync][members]")
{
    Apart a({"ada", "ben"});
    const std::map<std::string, std::int64_t> saw_ben{{a.id("ben"), 1}};
    SECTION("it had moved on from it")
    {
        const auto move = a.moves("ben");
        a.removes("ben", "ada", {}, {move});
        CHECK(refused_for(a.f.members(), a.id("ben"), "had been removed"));
        CHECK(a.on_list("ada"));
    }
    SECTION("it had joined again, and moved on apart from that")
    {
        const auto join = a.joins_again("ben", saw_ben);
        const auto move = a.moves("ben");
        a.removes("ben-", "ada", {}, {join, move});
        CHECK(refused_for(a.f.members(), a.id("ben-"), "had been removed"));
        CHECK(a.on_list("ada"));
    }
    SECTION("but it was on it, if the invite it joined again by had not seen it move there")
    {
        const auto move = a.moves("ben");
        const auto join = a.joins_again("ben", saw_ben, {move});
        const auto removal = a.removes("ben-", "ada", {}, {join});
        CHECK(a.counts(removal));
        CHECK_FALSE(a.on_list("ada"));
        CHECK(a.f.members().on_list(a.computers.at("ben").key.public_key()).size() == 2);
    }
    INFO(describe(a.f.members()));
    check_everywhere(a.f.store);
}

TEST_CASE("A signage machine moves to no other machine id", "[sync][members][signage]")
{
    Apart a({"ada"});
    auto sign = who("sign");
    a.f.admit(sign, Role::Signage);
    a.computers.emplace("sign", sign);
    a.to_begin_with = last_entries(a.f.store);
    const auto move = a.moves("sign");
    const auto name = a.writes("sign-", "name", {{"name", "Lobby"}}, {}, {});
    a.moves("sign-", 0, {name});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.role("sign") == Role::Signage);
    CHECK(refused_for(m, move.first, "a signage machine holds no library"));
    CHECK(refused_for(m, name.first, "written by a computer that is not a member"));
    CHECK(refused_for(m, a.id("sign--"), "from a machine id that is not a member"));
    check_everywhere(a.f.store);
}

TEST_CASE("A removal of a computer that had moved ends its say under each of its machine ids", "[sync][members]")
{
    Apart a({"ben", "zoe"});
    const auto move = a.moves("ben", 1000);
    const std::map<std::string, std::int64_t> held{{a.id("ben"), 4}, {a.id("ben-"), 2}};
    const auto removal = a.removes("church", "ben-", held, {move});
    SECTION("what it writes under the one it left, not having seen that")
    {
        const auto other = a.removes("ben", "zoe");
        CHECK_FALSE(a.counts(other));
        CHECK(a.role("zoe") == Role::Editor);
    }
    SECTION("a leave of the one it left, not having seen its move")
    {
        a.leaves("ben", 1000);
    }
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(removal));
    CHECK_FALSE(a.role("ben"));
    CHECK_FALSE(a.role("ben-"));
    CHECK(m.counted(a.id("ben")) == 4);
    CHECK(m.counted(a.id("ben-")) == 2);
    check_everywhere(a.f.store);
}

TEST_CASE("Of two removals of a computer made apart, one of which saw its move, both count", "[sync][members]")
{
    const auto saw_it_first = GENERATE(true, false);
    CAPTURE(saw_it_first);
    Apart a({"ada", "zoe"});
    const auto move = a.moves("ada");
    a.says_its_name(saw_it_first ? "zoe" : "church");
    const auto one = a.removes("church", "ada-", {{a.id("ada"), 9}, {a.id("ada-"), 9}}, {move});
    const auto two = a.removes("zoe", "ada", {{a.id("ada"), 3}});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(a.counts(one));
    CHECK(a.counts(two));
    CHECK_FALSE(a.role("ada"));
    CHECK_FALSE(a.role("ada-"));
    CHECK_FALSE(a.counts(move));
    check_everywhere(a.f.store);
}

TEST_CASE("Admin work of a computer made a viewer apart from it counts, once it had moved too", "[sync][members]")
{
    Apart a({"cid", "pew", "zoe"});
    a.makes("zoe", "cid", Role::Viewer);
    // Placed before the move, or after it.
    const bool first = GENERATE(true, false);
    CAPTURE(first);
    const auto move = first ? a.moves("cid", 0, {a.far_on("cid")}) : a.moves("cid");
    a.says_its_name("cid-");
    const auto removal = a.removes("cid-", "pew");
    INFO(describe(a.f.members()));
    CHECK(a.counts(move));
    CHECK(a.counts(removal));
    CHECK_FALSE(a.role("pew"));
    CHECK(a.role("cid-") == Role::Viewer);
    check_everywhere(a.f.store);
}

TEST_CASE("A computer removed after it changed the password is back by no move of its own", "[sync][members]")
{
    Apart a({"ada", "zoe"});
    const auto changed = SigningKey::generate();
    const auto password = a.gives("ada", "admin", changed);
    const auto removal = a.removes("zoe", "ada", {}, {password}, &changed);
    // As if made before the password was changed.
    a.computers.emplace("ada-", moving(a.computers.at("ada")));
    write_move(a.f.store, a.computers.at("ada"), {{"church", 1}, {a.id("ada"), 1}});
    INFO(describe(a.f.members()));
    CHECK(a.counts(password));
    CHECK(a.counts(removal));
    CHECK_FALSE(a.role("ada"));
    CHECK_FALSE(a.role("ada-"));
    check_everywhere(a.f.store);
}

TEST_CASE("A list with thousands of moves and leaves of one computer is read, and that computer is off it",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    EntryStore store;
    for (const auto& machine : entry_machines(f.store)) {
        for (const auto n : entry_numbers(f.store, machine)) {
            keep_entry(store, entry_text(f.store, machine, n));
        }
    }
    // Each move apart from the leave of the id it moves from.
    constexpr int k_moves = 2500;
    for (int n = 0; n < k_moves; ++n) {
        write_move(store, laptop, {{laptop.machine, 1}});
        write_entry(store, laptop, 2, json::object(), "leave", {{"files_kept", 0}}, {});
        laptop = moving(laptop);
    }
    const auto m = read_members(store, k_library);
    CHECK(m.waiting.empty());
    CHECK(m.refused.empty());
    CHECK(m.on_list(laptop.key.public_key()).empty());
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
        return unseal(entry_text(f.store, laptop.machine, 1), "entry").body.at("invite").get<std::string>();
    };
    // A computer that has seen nothing since the invite was made, as a viewer
    // with the list could pretend to be.
    const json first_entries = read_invite(code).invite.seen;

    SECTION("the secret is not on the list")
    {
        CHECK(entry_text(f.store, laptop.machine, 1)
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
        write_entry(f.store, thief, 1, first_entries, "join",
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
        write_entry(f.store, thief, 1, first_entries, "join",
                    {{"computer", {{"machine", thief.machine}, {"key", thief.key.public_key().base64()}}},
                     {"invite", invite_on_the_list()}},
                    {{seventhslide::sync::k_signed_as_invite, &other}});
        CHECK(f.members().find(thief.machine) == nullptr);
        CHECK(refused_for(f.members(), thief.machine, "does not prove"));
    }
    SECTION("the laptop's entry proves the invite for the laptop only")
    {
        const auto entry = entry_text(f.store, laptop.machine, 1);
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
    bare.seen = {f.members().founding};
    auto body = bare.to_json();
    body.erase("proof");
    const auto sealed = seal(body, {{k_signed_as_admin, &f.admin()}});
    CHECK_THROWS_WITH(read_invite(sealed), ContainsSubstring("no proof"));

    auto laptop = who("laptop");
    const auto one_time = SigningKey::generate();
    const json computer{{"machine", laptop.machine}, {"key", laptop.key.public_key().base64()}};
    const auto entry = member_entry(f.store, k_library, laptop, 1, {{"church", 1}}, "join",
                                    {{"computer", computer}, {"invite", sealed}},
                                    {{seventhslide::sync::k_signed_as_invite, &one_time}});
    CHECK_THROWS_WITH(offer(f.store, entry), ContainsSubstring("no proof"));
    CHECK_FALSE(seventhslide::sync::proved_invite(entry, k_library, laptop.key.public_key()).has_value());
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
    CHECK(viewer.invite.seen == std::vector{m.founding});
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

TEST_CASE("Invites made away from the other computers each let one in where nothing of that was heard",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    FolderStore server(f.dir.path / "server");
    copy_member_entries(f.store, server);
    const auto known = f.members().ends;
    const bool says_more = GENERATE(false, true);
    MemberLog adas(f.store, ada, k_library);
    for (auto* maker : {&f.log, &adas, &f.log}) {
        const auto invite = read_invite(maker->invite(Role::Editor, k_expires, f.admin()));
        CHECK(invite.invite.seen == known);
        if (says_more) {
            f.log.rename("Office");
            adas.set_addresses({"192.168.1.20:8766"});
        }
        auto one = who("one");
        join(server, one, invite);
        const auto list = read_members(server, k_library);
        INFO(describe(list));
        CHECK(list.waiting.empty());
        REQUIRE(list.find(one.machine) != nullptr);
        CHECK(list.may_write(one.machine));
    }
    // Used, once what says they were made has come too.
    copy_member_entries(f.store, server);
    const auto list = read_members(server, k_library);
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.invites.empty());
    CHECK(list.members.size() == 5);
}

TEST_CASE("A join waits for what was done to the list before its invite was made", "[sync][members]")
{
    Founded f;
    FolderStore server(f.dir.path / "server");
    copy_member_entries(f.store, server);
    const auto withdrawn = f.invited();
    f.log.withdraw_invite(withdrawn.invite.id, f.admin());
    f.log.rename("Office");
    const auto invite = f.invited();
    // The withdrawal, which the name rests on.
    CHECK(invite.invite.seen == std::vector{entry_digest(f.store, "church", 3)});
    auto pew = who("pew");
    join(server, pew, invite);
    CHECK(read_members(server, k_library).waiting.size() == 1);
    copy_member_entries(f.store, server);
    const auto list = read_members(server, k_library);
    INFO(describe(list));
    CHECK(list.waiting.empty());
    CHECK(list.may_write(pew.machine));
}

TEST_CASE("An invite names fewer than a hundred entries, those that say other invites where there are more",
          "[sync][members]")
{
    seventhslide::test::ensure_qt_application();
    EntryStore store;
    EntryStore at_ada;
    MemberLog log(store, who("church"), k_library);
    const auto admin = log.found(k_passphrase, k_quick).admin;
    const auto first = read_invite(log.invite(Role::Editor, k_expires, admin));
    auto ada = who("ada");
    join(store, ada, first);
    copy_member_entries(store, at_ada);
    MemberLog adas(at_ada, ada, k_library);
    // Ada's join is one of them.
    const std::size_t joins = GENERATE(99U, 100U, 101U);
    for (std::size_t n = 1; n < joins; ++n) {
        auto one = who("one");
        join_by_hand(n % 2 == 0 ? store : at_ada, one, first);
    }
    static_cast<void>(log.invite(Role::Editor, k_expires, admin));
    static_cast<void>(adas.invite(Role::Editor, k_expires, admin));
    copy_member_entries(at_ada, store);
    // The two that say those invites, which name the joins.
    const auto ends = read_members(store, k_library).ends;
    REQUIRE(ends.size() == 2);
    const auto last = read_invite(log.invite(Role::Editor, k_expires, admin));
    if (joins < 100) {
        CHECK(last.invite.seen.size() == joins);
    } else {
        CHECK(std::ranges::is_permutation(last.invite.seen, ends));
    }
    auto pew = who("pew");
    join(store, pew, last);
    const auto list = read_members(store, k_library);
    CHECK(list.waiting.empty());
    CHECK(list.may_write(pew.machine));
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
    copy_member_entries(f.store, laptop_store);
    MemberLog on_laptop(laptop_store, laptop, k_library);
    auto pew = who("pew");

    SECTION("a join made apart from the withdrawal does not count")
    {
        // The pew joins at the church, which makes it a viewer; the laptop,
        // apart, withdraws the invite.
        join(f.store, pew, code);
        f.log.set_role(pew.machine, Role::Viewer, f.admin());
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_member_entries(laptop_store, f.store);
        copy_member_entries(f.store, laptop_store);
        const auto at_church = f.members();
        const auto at_laptop = read_members(laptop_store, k_library);
        INFO(describe(at_church));
        for (const auto* m : {&at_church, &at_laptop}) {
            CHECK(m->find(pew.machine) == nullptr);
            CHECK(refused_for(*m, pew.machine, "its invite was withdrawn"));
            CHECK(refused_for(*m, "church", "of no effect"));
            CHECK(m->invites_withdrawn.contains(code.invite.id));
        }
        CHECK(at_church.members == at_laptop.members);
    }
    SECTION("a join the withdrawal had seen stands")
    {
        join(f.store, pew, code);
        copy_member_entries(f.store, laptop_store);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_member_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine) != nullptr);
        CHECK(m.refused.empty());
    }
    SECTION("a withdrawal made with a password changed meanwhile counts all the same")
    {
        join(f.store, pew, code);
        f.log.replace_admin("roses of sharon", f.admin(), k_quick);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_member_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine) == nullptr);
        CHECK(refused_for(m, pew.machine, "its invite was withdrawn"));
        CHECK(m.invites_withdrawn.contains(code.invite.id));
    }
    SECTION("a withdrawal made with a password that a use of the recovery code ended does not count")
    {
        join(f.store, pew, code);
        f.log.replace_admin("roses of sharon",
                            *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code), k_quick);
        on_laptop.withdraw_invite(code.invite.id, f.admin());
        copy_member_entries(laptop_store, f.store);
        const auto m = f.members();
        INFO(describe(m));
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
    copy_member_entries(f.store, laptop_store);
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
        copy_member_entries(f.store, laptop_store);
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
    CHECK((behind.empty() || (at_church.find(behind) != nullptr && at_church.find(behind)->removed)));
    CHECK(at_church.find(laptop.machine)->name == "Ada's laptop");
    CHECK(at_church.find(stage.machine)->removed == removed);
    CHECK(at_church.waiting.empty());
    CHECK(at_church.members == at_laptop.members);
    CHECK(at_church.refused.size() == at_laptop.refused.size());
    REQUIRE(entry_machines(f.store) == entry_machines(laptop_store));
    for (const auto& machine : entry_machines(f.store)) {
        CHECK(entry_numbers(f.store, machine) == entry_numbers(laptop_store, machine));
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
    copy_member_entries(f.store, elsewhere);
    auto server = who("server");
    join(elsewhere, server, code);
    f.log.withdraw_invite(code.invite.id, f.admin());
    copy_member_entries(elsewhere, f.store);

    // Another computer joins by an invite of its own as number 2 of the
    // server's.
    const Identity stranger{server.machine, "Stranger", SigningKey::generate()};
    const auto invite = read_invite(second);
    REQUIRE(invite.secret.has_value());
    const json computer{{"machine", server.machine}, {"key", stranger.key.public_key().base64()}, {"name", "Stranger"}};
    const auto theirs = member_entry(
        elsewhere, k_library, stranger, 2, json::object(), "join", {{"computer", computer}, {"invite", invite.sealed}},
        {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    CHECK_THROWS_WITH(offer(elsewhere, theirs), ContainsSubstring("by its own first entry alone"));

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(server.machine) == nullptr);
    REQUIRE(m.key_of(server.machine) != nullptr);
    CHECK(*m.key_of(server.machine) == server.key.public_key());
    // So the server's own next entry is taken, and no other's.
    const auto name = [&](const Identity& by) {
        return member_entry(f.store, k_library, by, 2, json::object(), "name", {{"name", "x"}}, {});
    };
    CHECK_NOTHROW(offer(f.store, name(server)));
    CHECK_THROWS_WITH(offer(f.store, name(stranger)), ContainsSubstring("names no entry before it"));
}

TEST_CASE("Only a computer holding the admin key says an invite was made or withdrawn",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    const auto code = f.invited();
    const auto next = static_cast<std::int64_t>(entry_numbers(f.store, pew.machine).size()) + 1;
    // Signed by the pew alone: no admin key.
    write_entry(f.store, pew, next, seen_in(f.store), "withdraw", {{"invite", code.invite.id}}, {});
    write_entry(f.store, pew, next + 1, seen_in(f.store), "invite",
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
        for (const auto n : entry_numbers(f.store, "church")) {
            keep_entry(apart, entry_text(f.store, "church", n));
        }
        join(apart, second, read_invite(code));
        copy_member_entries(apart, f.store);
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

TEST_CASE("Joins written in numbers on an invite whose use they saw let no one in, and make the admin's entries no "
          "larger",
          "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    const auto invite = f.invited();
    join(f.store, laptop, invite);
    REQUIRE(f.members().find(laptop.machine) != nullptr);
    // The laptop's code, kept: many joins by it, each a computer of its own,
    // each having seen the laptop's.
    const auto seen = seen_in(f.store);
    for (unsigned n = 0; n < 400; ++n) {
        auto junk = who("junk");
        join_by_hand(f.store, junk, invite, seen);
    }
    const auto m = f.members();
    INFO(describe(m).substr(0, 2000));
    CHECK(m.members.size() == 2);
    CHECK(m.find(laptop.machine) != nullptr);
    CHECK(m.refused.size() == 400);
    // No computer ever had them on its list: they are nobody.
    CHECK(m.never_on.empty());
    // The admin's work goes on: once it has named them, its entries are as small as before.
    f.log.remove(laptop.machine, f.admin());
    f.log.set_size_limit(1000, f.admin());
    CHECK(f.members().size_limit == 1000);
    CHECK(entry_text(f.store, "church", entry_numbers(f.store, "church").back()).size()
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
    CHECK(entry_numbers(fresh, again.machine) == std::vector<std::int64_t>{1});
    copy_member_entries(fresh, f.store);
    copy_member_entries(f.store, fresh);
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
    copy_member_entries(fresh, f.store);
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
        const auto apart = seen_in(f.store);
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
        copy_member_entries(fresh, f.store);
        auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.find(laptop.machine)->removed);
        CHECK(m.find(laptop.machine)->name == "Before");
        CHECK(m.on_list(laptop.key.public_key()) == std::vector{m.find(again.machine)});
        // Written having seen its join again: refused.
        write_entry(f.store, laptop, 3, seen_in(f.store), "name", {{"name", "After"}}, {});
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
    const auto apart = seen_in(f.store);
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
        write_entry(f.store, laptop, 2, seen_in(f.store), "join",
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
        join_by_hand(f.store, second, code, seen_in(f.store));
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
    copy_member_entries(f.store, apart);

    MemberLog(f.store, office, k_library).set_role(laptop.machine, Role::Viewer, f.admin());
    f.log.set_role(laptop.machine, Role::Editor, f.admin());
    f.log.remove(laptop.machine, f.admin());
    MemberLog(apart, choir, k_library).remove(office.machine, f.admin());
    copy_member_entries(apart, f.store);
    auto copy = who("copy");
    join_by_hand(f.store, copy, code);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.on_list(laptop.key.public_key()).empty());
    CHECK(refused_for(m, copy.machine, "its invite was withdrawn"));
    check_everywhere(f.store);
}

TEST_CASE("A computer removed is not on the list by a join that did not count then, whatever comes of it since",
          "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto choir = who("choir");
    auto laptop = who("laptop");
    f.admit(office);
    f.admit(choir);
    f.admit(laptop);
    const auto code = f.invited();
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / choir.machine);
    copy_member_entries(f.store, apart);

    MemberLog(f.store, office, k_library).withdraw_invite(code.invite.id, f.admin());
    auto again = laptop;
    join_by_hand(f.store, again, code);
    REQUIRE(refused_for(f.members(), again.machine, "its invite was withdrawn"));
    f.log.remove(laptop.machine, f.admin());
    // That it was withdrawn is cancelled.
    MemberLog(apart, choir, k_library).remove(office.machine, f.admin());
    copy_member_entries(apart, f.store);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.find(office.machine)->removed);
    CHECK(refused_for(m, again.machine, "apart from its computer's removal"));
    CHECK(m.on_list(laptop.key.public_key()).empty());
    // Nor does its code let another in.
    auto second = who("second");
    join_by_hand(f.store, second, code);
    CHECK(refused_for(f.members(), second.machine, "its invite was withdrawn"));
    check_everywhere(f.store);
}

TEST_CASE("A computer removed under the machine id it joined again by is not back under the one before, once that join "
          "is cancelled",
          "[sync][members]")
{
    Founded f;
    auto choir = who("choir");
    auto laptop = who("laptop");
    f.admit(choir);
    f.admit(laptop);
    const auto code = f.invited();
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / choir.machine);
    copy_member_entries(f.store, apart);

    auto again = laptop;
    join(f.store, again, code);
    REQUIRE(f.members().find(laptop.machine)->removed);
    f.log.remove(again.machine, f.admin());
    MemberLog(apart, choir, k_library).withdraw_invite(code.invite.id, f.admin());
    copy_member_entries(apart, f.store);
    const auto m = f.members();
    INFO(describe(m));
    CHECK(refused_for(m, again.machine, "its invite was withdrawn"));
    CHECK(m.on_list(laptop.key.public_key()).empty());
    check_everywhere(f.store);
}

TEST_CASE("The list says whether its recovery code came from the founding by uses alone", "[sync][members]")
{
    Founded f;
    CHECK(f.members().recovery_sure);
    const auto founding = seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    const auto used = f.log.replace_admin("roses of sharon", *founding, k_quick);
    CHECK(f.members().recovery_sure);
    const auto by_password = seventhslide::sync::key_from_recovery_code(f.log.replace_recovery(used.admin));
    CHECK_FALSE(f.members().recovery_sure);
    f.log.replace_admin("mustard seeds", *by_password, k_quick);
    CHECK_FALSE(f.members().recovery_sure);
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
    copy_member_entries(f.store, at_office);
    auto laptop = who("laptop");
    f.admit(laptop);
    // Of two joins of one second, that of the lower id is the earlier.
    const auto made = MemberLog(at_office, office, k_library).invite(Role::Editor, k_expires, f.admin());
    const auto code = one_with(read_invite(made),
                               f.admin(), [&](const auto& invite) {
                                   return laptop.machine < joining(laptop, invite).machine;
                               });
    REQUIRE(std::ranges::find(code.invite.seen, entry_digest(f.store, laptop.machine, 1)) == code.invite.seen.end());

    FolderStore fresh(dir.path / laptop.machine);
    auto again = laptop;
    join(fresh, again, code);
    for (auto* from : {&fresh, &at_office}) {
        copy_member_entries(*from, f.store);
    }
    for (auto* to : {&fresh, &at_office}) {
        copy_member_entries(f.store, *to);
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
    copy_member_entries(fresh, f.store);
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
        copy_member_entries(f.store, at_office);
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
        copy_member_entries(fresh, f.store);
        copy_member_entries(at_office, f.store);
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
        copy_member_entries(f.store, at_laptop);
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
        copy_member_entries(at_laptop, f.store);
        copy_member_entries(fresh, f.store);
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
    auto body = unseal(entry_text(f.store, "church", 1), "A member list entry").body;
    body["format"] = seventhslide::sync::k_member_format - 1;
    seventhslide::test::TempDir dir;
    FolderStore earlier(dir.path / "sync");
    keep_entry(earlier, seal(body, {{k_signed_as_computer, &f.church.key}, {k_signed_as_admin, &f.admin()}}));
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

TEST_CASE("An invite of another version says which computer to update", "[sync][members]")
{
    Founded f;
    auto invite = f.invited().invite.to_json();
    const auto read = [&] { return read_invite(seal(invite, {{k_signed_as_admin, &f.admin()}})); };
    CHECK_NOTHROW(read());
    invite["format"] = seventhslide::sync::k_invite_format + 1;
    invite.erase("seen");
    CHECK_THROWS_WITH(read(), "This invite was made by a newer SeventhSlide. Update SeventhSlide on this computer, "
                              "then use the invite again.");
    invite.erase("format");
    invite["seen"] = {{"church", 3}};
    CHECK_THROWS_WITH(read(), "This invite was made by an earlier SeventhSlide. Update SeventhSlide on the computer "
                              "that made it, then ask for a new one.");
}

TEST_CASE("An entry that saw one not here waits for it", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "sync");
    copy_member_entries(f.store, other);
    f.admit(laptop);
    f.log.set_size_limit(10, f.admin());  // seen: laptop's join

    // A store with the church's entries but not the laptop's join.
    for (const auto n : entry_numbers(f.store, "church")) {
        if (entry_numbers(other, "church").size() < static_cast<std::size_t>(n)) {
            keep_entry(other, entry_text(f.store, "church", n));
        }
    }
    // It may say anything of who is on the list: until that has come, nothing goes by it.
    const auto waits = seventhslide::sync::member_list(other, k_library);
    CHECK(waits.lost());
    CHECK(waits.now() == nullptr);
    REQUIRE(waits.but_for_lost() != nullptr);
    CHECK(waits.but_for_lost()->size_limit == 0);
    REQUIRE(waits.but_for_lost()->waiting.size() == 1);
    CHECK(waits.but_for_lost()->waiting[0].machine == "church");
    CHECK_THROWS_AS(MemberLog(other, f.church, k_library).rename("Church"), StoreUnreadable);

    copy_member_entries(f.store, other);
    const auto m = read_members(other, k_library);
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
        write_entry(f.store, stranger, 1, seen_in(f.store), "join",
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
        const auto next = entry_numbers(f.store, "church").back() + 1;
        write_entry(f.store, f.church, next, seen_in(f.store), "role",
                    {{"target", laptop.machine}, {"role", "viewer"}}, {{k_signed_as_admin, &f.admin()}});
        CHECK(f.members().refused.size() == 1);
        CHECK(f.members().find(laptop.machine)->role == Role::Editor);
    }
    SECTION("a machine id that would leave the folder")
    {
        const auto code = f.log.invite(Role::Editor, k_expires, f.admin());
        const Identity escaping{"x", "x", stranger.key};
        write_entry(f.store, escaping, 1, seen_in(f.store), "join",
                    {{"computer", {{"machine", "../../escape"}, {"key", stranger.key.public_key().base64()}}},
                     {"invite", read_invite(code).sealed}},
                    {});
        CHECK(f.members().find("../../escape") == nullptr);
        CHECK_THROWS_AS(f.store.write_entry({"../../escape", 1, std::string(64, 'a')}, "{}"), std::invalid_argument);
        CHECK_THROWS_AS(f.store.sequences(Numbered::Changes, ".."), std::invalid_argument);
        CHECK_THROWS_AS(f.store.read_admin_key("../../../etc/settings"), std::invalid_argument);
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
    // The gate lets the move in.
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    for (const auto& name : f.store.entries()) {
        if (name.machine != moved.machine) {
            elsewhere.write_entry(name, f.store.read_entry(name));
        }
    }
    CHECK_NOTHROW(offer(elsewhere, entry_text(f.store, moved.machine, 1)));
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
        write_move(f.store, thief, seen_in(f.store));
        const auto m = f.members();
        CHECK(refused_for(m, moving(thief).machine, "not this computer's"));
        CHECK(m.find(moving(thief).machine) == nullptr);
        CHECK_FALSE(m.find(laptop.machine)->removed);
    }
    SECTION("an id off the list")
    {
        MemberLog(f.store, laptop, k_library).leave();
        CHECK_THROWS(MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0));
        write_move(f.store, laptop, seen_in(f.store));
        const auto m = f.members();
        CHECK(refused_for(m, moving(laptop).machine, "off the list"));
        CHECK(m.find(moving(laptop).machine) == nullptr);
    }
    SECTION("once: asked again, its move is there")
    {
        for (int i = 0; i < 2; ++i) {
            MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0);
        }
        CHECK(entry_numbers(f.store, moving(laptop).machine) == std::vector<std::int64_t>{1});
    }
    SECTION("to one that does not follow its own")
    {
        const auto elsewhere = moving(moving(laptop));
        CHECK_THROWS_AS(MemberLog(f.store, elsewhere, k_library).move(laptop.machine, 0), std::logic_error);
        CHECK(entry_numbers(f.store, elsewhere.machine).empty());
        write_entry(f.store, elsewhere, 1, seen_in(f.store), "move",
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
        copy_member_entries(f.store, at_office);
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
        copy_member_entries(at_office, f.store);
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
        copy_member_entries(f.store, at_office);
        if (move_first) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, laptop);
        }
        MemberLog(f.store, moving(laptop), k_library).move(laptop.machine, 0);
        MemberLog(at_office, office, k_library).remove(laptop.machine, f.admin());
        copy_member_entries(at_office, f.store);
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
    copy_member_entries(f.store, elsewhere);
    MemberLog(elsewhere, f.church, k_library).set_size_limit(1, f.admin());
    join(elsewhere, laptop,
         read_invite(MemberLog(elsewhere, f.church, k_library).invite(Role::Editor, k_expires, f.admin())));
    for (const auto n : entry_numbers(elsewhere, laptop.machine)) {
        keep_entry(f.store, entry_text(elsewhere, laptop.machine, n));
    }
    auto m = f.members();
    REQUIRE(m.find(laptop.machine) == nullptr);
    REQUIRE_FALSE(m.waiting.empty());
    CHECK_FALSE(m.turned_away(laptop.machine));
    // The church removed it, and its move made apart from that is cancelled.
    copy_member_entries(elsewhere, f.store);
    REQUIRE(f.members().find(laptop.machine) != nullptr);
    CHECK_FALSE(f.members().turned_away(laptop.machine));
    seventhslide::test::TempDir moved_dir;
    FolderStore at_laptop(moved_dir.path / "sync");
    copy_member_entries(f.store, at_laptop);
    f.log.remove(laptop.machine, f.admin());
    MemberLog(at_laptop, moving(laptop), k_library).move(laptop.machine, 0);
    copy_member_entries(at_laptop, f.store);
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
    copy_member_entries(f.store, at_laptop);
    if (!move_first) {
        rename_often(at_laptop, laptop);
    }
    seventhslide::sync::MemberLog(at_laptop, moved, k_library).move(laptop.machine, 5);
    if (heard) {
        copy_member_entries(at_laptop, f.store);
    }
    end_with(f, laptop.machine, {{"church", 1}, {laptop.machine, 5}}, false);
    copy_member_entries(at_laptop, f.store);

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
    CHECK(entry_numbers(f.store, laptop.machine) == std::vector<std::int64_t>{1});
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

TEST_CASE("Of a computer made a viewer again no more files come to count by a move as if before than that admin had, and "
          "of one removed none do",
          "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    // An editor that moved as a viewer: none of its files count until it moves once more.
    const auto now = moving(pew);
    seventhslide::sync::MemberLog(f.store, now, k_library).move(pew.machine, 0);
    f.log.set_role(now.machine, Role::Editor, f.admin());
    REQUIRE(f.members().find(now.machine)->to_move());
    seventhslide::test::TempDir dir;
    FolderStore apart(dir.path / "sync");
    copy_member_entries(f.store, apart);

    const bool removed = GENERATE(true, false);
    CAPTURE(removed);
    end_with(f, now.machine, {{"church", 1}, {now.machine, 2}}, removed);
    CHECK(f.members().counted(now.machine) == 0);
    seventhslide::sync::MemberLog(apart, moving(now), k_library).move(now.machine, 1000);
    copy_member_entries(apart, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.counted(now.machine) == (removed ? 0 : 2));
    CHECK(m.find(now.machine)->removed);
    CHECK((m.find(moving(now).machine) == nullptr) == removed);
    CHECK(m.counted(moving(now).machine) == 0);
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
        // Its writer was removed meanwhile.
        f.admit(office);
        copy_member_entries(f.store, at_office);
        // Placed before the one that counts, and after it.
        if (GENERATE(true, false)) {
            rename_often(at_office, office);
        } else {
            rename_often(f.store, f.church);
        }
        MemberLog(at_office, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        f.log.remove(office.machine, f.admin());
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        copy_member_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.find(pew.machine)->role == Role::Editor);
        CHECK(m.counted(pew.machine) == 0);
        CHECK(m.find(pew.machine)->to_move());
    }
    SECTION("by a computer made a viewer apart from it, before it moved or once it had: that one counts")
    {
        f.admit(office);
        copy_member_entries(f.store, at_office);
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
        copy_member_entries(at_office, f.store);
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.refused.empty());
        CHECK(m.counted(pew.machine) == seventhslide::sync::k_all_files);
        CHECK_FALSE(m.find(pew.machine)->to_move());
    }
    SECTION("after the one that does: its files count as they did")
    {
        f.admit(office);
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        end_with(f, pew.machine, {{"church", 1}, {pew.machine, 50}}, false);
        copy_member_entries(f.store, at_office);
        MemberLog(at_office, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        f.log.replace_admin("roses of sharon", old_admin, k_quick);
        copy_member_entries(at_office, f.store);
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
    SECTION("with a key given by a use of the recovery code that never counted: all its files count")
    {
        f.admit(office, Role::Viewer);
        MemberLog log(f.store, office, k_library);
        const auto code = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
        const auto used = log.replace_admin("roses of sharon", code, k_quick);
        log.set_role(pew.machine, Role::Editor, used.admin);
        CHECK(refused_for(f.members(), office.machine, "written by a computer that may not"));
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.counted(pew.machine) == seventhslide::sync::k_all_files);
        CHECK_FALSE(m.find(pew.machine)->to_move());
    }
    SECTION("by a computer that had not seen it come in: all its files count")
    {
        const auto n = entry_numbers(f.store, "church").back() + 1;
        write_entry(f.store, f.church, n, json::object(), "role", {{"target", pew.machine}, {"role", "editor"}},
                    {{k_signed_as_admin, &old_admin}});
        CHECK(refused_for(f.members(), "church", "about a computer that is not a member"));
        f.log.set_role(pew.machine, Role::Editor, f.admin());
        const auto m = f.members();
        INFO(describe(m));
        CHECK(m.counted(pew.machine) == seventhslide::sync::k_all_files);
        CHECK_FALSE(m.find(pew.machine)->to_move());
    }
    SECTION("with a key its writer had seen ended: all its files count")
    {
        f.admit(office);
        const auto changed = f.log.replace_admin("roses of sharon", old_admin, k_quick);
        MemberLog(f.store, office, k_library).set_role(pew.machine, Role::Editor, old_admin);
        CHECK(refused_for(f.members(), office.machine, "not signed by the library's admin key"));
        f.log.set_role(pew.machine, Role::Editor, changed.admin);
        const auto m = f.members();
        CHECK(m.counted(pew.machine) == seventhslide::sync::k_all_files);
        CHECK_FALSE(m.find(pew.machine)->to_move());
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
    copy_member_entries(f.store, at_laptop);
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
    copy_member_entries(at_laptop, f.store);

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.never_on.size() == ids.size());
    seventhslide::sync::Vouches vouches(f.store);
    std::int64_t churchs = 0;
    for (const auto& id : ids) {
        CAPTURE(id.machine);
        CHECK(m.find(id.machine) == nullptr);
        CHECK(m.turned_away(id.machine));
        REQUIRE(m.key_of(id.machine) != nullptr);
        CHECK(*m.key_of(id.machine) == laptop.key.public_key());
        CHECK(m.holds_library(id.machine) == (role == Role::Editor));

        seventhslide::sync::FileChanges file;
        file.file = {id.machine, 1};
        file.last = 1;
        file.counter = 1;
        file.records[{"songs", std::string(32, 'a')}].fields["title"].value = "Joy";
        const auto text = seventhslide::sync::write_change_file({k_library, "Laptop", "2026-12-25T10:00:00Z"}, file,
                                                                laptop.key).text;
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
        join_by_hand(f.store, stranger, invite, seen_in(f.store));
        CHECK(refused_for(f.members(), stranger.machine, "used already"));
    }
    SECTION("by a join with another's key")
    {
        const auto invite = f.invited();
        stranger.machine = joining(ada, invite).machine;
        write_entry(f.store, stranger, 1, seen_in(f.store), "join",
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
        write_entry(f.store, ada, 2, seen_in(f.store), "admin", gives,
                    {{seventhslide::sync::k_signed_as_recovery, &*code}});
        CHECK(f.members().admin == given.public_key());
    }
    SECTION("not a password of its writer's own")
    {
        write_entry(f.store, ada, 2, seen_in(f.store), "admin", {{"admin", given.public_key().base64()}},
                    {{k_signed_as_admin, &own}});
        CHECK(f.members().admin == f.admin().public_key());
    }
    SECTION("nor a code of its writer's own, whatever gave it")
    {
        // The code gives a new code only together with a new password.
        if (GENERATE(true, false)) {
            write_entry(f.store, ada, 2, seen_in(f.store), "recovery",
                        {{"recovery", own.public_key().base64()}},
                        {{seventhslide::sync::k_signed_as_recovery, &*code}});
        } else {
            MemberLog(f.store, ada, k_library).rename("Ada");
        }
        write_entry(f.store, ada, 3, seen_in(f.store), "admin", gives,
                    {{seventhslide::sync::k_signed_as_recovery, &own}});
        CHECK(f.members().admin == f.admin().public_key());
    }
}

TEST_CASE("An admin's computer has another's files up to the first that is missing", "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    f.wrote(ada.machine, 3);
    f.store.write(Numbered::Changes, ada.machine, 5, "{}");
    CHECK(seventhslide::sync::files_here(f.store, f.members(), {}) == Counts{{ada.machine, 3}});
    // Held by a snapshot through 4, the fifth comes after them; a computer off the
    // list counts nothing.
    CHECK(seventhslide::sync::files_here(f.store, f.members(), {{ada.machine, 4}, {"stranger", 9}})
          == Counts{{ada.machine, 5}});
    CHECK(seventhslide::sync::files_here(f.store, f.members(), {{ada.machine, 2}}) == Counts{{ada.machine, 3}});
    CHECK(seventhslide::sync::files_here(f.store, f.members(), {{ada.machine, 50}}) == Counts{{ada.machine, 50}});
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

TEST_CASE("Of a computer removed twice as many files count as the removal with the fewest has it, though it joins "
          "again by an invite that had heard of one alone",
          "[sync][members]")
{
    Apart a({"ada", "ben", "cid"});
    const std::string first = a.id("ben") < a.id("cid") ? "ben" : "cid";
    const std::string second = first == "ben" ? "cid" : "ben";
    const auto fewest = GENERATE(false, true);
    CAPTURE(fewest);
    a.removes(first, "ada", {{a.id("ada"), fewest ? 4 : 10}});
    const auto later = a.removes(second, "ada", {{a.id("ada"), fewest ? 10 : 4}});
    a.joins_again("ada", {{a.id("ada"), 1}, {a.id(second), later.second}}, {later});
    const auto m = a.f.members();
    INFO(describe(m));
    CHECK(m.refused.empty());
    CHECK_FALSE(a.role("ada"));
    CHECK(a.role("ada+") == Role::Editor);
    CHECK(m.counted(a.id("ada")) == 4);
    check_everywhere(a.f.store);
}

TEST_CASE("A computer removed again by an admin who has few of its files keeps those that another built on since",
          "[sync][members]")
{
    Apart a({"ada", "ben", "zoe"});
    const auto removal = a.removes("ada", "zoe", {{a.id("zoe"), 10}, {a.id("ben"), 3}});
    a.removes("church", "zoe", {{a.id("zoe"), 2}, {a.id("ben"), 1}}, {removal});
    const auto m = a.f.members();
    CHECK(m.counted(a.id("zoe")) == 2);
    seventhslide::sync::Vouches vouches(a.f.store);
    seventhslide::sync::FileLabel label;
    label.file = {a.id("ben"), 4};
    label.seen = {{a.id("zoe"), 10}};
    vouches.add(label);
    CHECK(vouches.up_to(a.id("zoe"), m) == 10);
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
    write_entry(f.store, by, 2, seen_in(f.store), "join",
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

TEST_CASE("Whoever left with many files said to be there writes no more of them once an admin removes it, nor by "
          "another's word",
          "[sync][members]")
{
    const auto joins_again = GENERATE(true, false);
    CAPTURE(joins_again);
    constexpr std::int64_t many = std::int64_t{1} << 60;
    Founded f;
    auto ben = who("ben");
    auto zoe = who("zoe");
    f.admit(ben);
    f.admit(zoe);
    const std::map<std::string, std::int64_t> held{{"church", 1}, {ben.machine, 5}, {zoe.machine, 5}};
    auto& log = static_cast<seventhslide::sync::MemberLog&>(f.log);
    log.remove(ben.machine, held, f.admin());
    const auto before = zoe.machine;
    seventhslide::sync::MemberLog(f.store, zoe, k_library).leave(many);
    if (joins_again) {
        f.admit(zoe);
    }
    log.remove(zoe.machine, held, f.admin());

    const auto m = f.members();
    INFO(describe(m));
    CHECK(m.on_list(zoe.key.public_key()).empty());
    CHECK(m.counted(before) == 5);
    CHECK_FALSE(m.may_have_written(before, 6));
    seventhslide::sync::Vouches vouches(f.store);
    vouches.add(made_on(before, 1000, {{ben.machine, 1000}}));
    CHECK(vouches.up_to(ben.machine, m) == 0);
    check_everywhere(f.store);
}

TEST_CASE("Only a file that counts makes more of others' count", "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto pew = who("pew");
    auto ben = who("ben");
    auto zoe = who("zoe");
    f.admit(office);
    f.admit(pew, Role::Viewer);
    f.admit(ben);
    f.admit(zoe);
    end_with(f, ben.machine, {{"church", 1}});
    f.wrote(zoe.machine, 1);
    f.log.remove(zoe.machine, f.admin());
    REQUIRE(f.members().counted(zoe.machine) == 1);
    const Gate gate(f.members());
    CHECK(gate.would_raise({office.machine, 1}, ben.machine, 3));
    CHECK_FALSE(gate.would_raise({pew.machine, 1}, ben.machine, 3));
    CHECK_FALSE(gate.would_raise({zoe.machine, 2}, ben.machine, 3));
}

TEST_CASE("A computer's machine ids include those of moves that do not count", "[sync][members]")
{
    Founded f;
    auto laptop = who("laptop");
    f.admit(laptop);
    FolderStore away(f.dir.path / "away");
    copy_member_entries(f.store, away);
    const auto moved = moving(laptop);
    MemberLog(away, moved, k_library).move(laptop.machine, 0);
    const auto once_more = moving(moved);
    MemberLog(away, once_more, k_library).move(moved.machine, 0);
    f.log.remove(laptop.machine, f.admin());
    take_entries(away, f.store);
    const auto m = f.members();
    CHECK(m.find(moved.machine) == nullptr);
    CHECK(seventhslide::sync::ids_of(m, laptop.machine, laptop.key.public_key())
          == std::vector{laptop.machine, moved.machine, once_more.machine});
}

TEST_CASE("Files count on the word of what a store holds now, as after a start of the app", "[sync][members]")
{
    Founded f;
    auto office = who("office");
    auto laptop = who("laptop");
    auto ben = who("ben");
    f.admit(office);
    f.admit(laptop);
    f.admit(ben);
    end_with(f, ben.machine, {{"church", 1}});
    FaultStore store(f.dir.path / "sync");
    seventhslide::sync::Vouches vouches(store);
    const auto write_file = [&](const Identity& by, std::int64_t sequence, const Counts& seen) {
        seventhslide::sync::ChangeFile file;
        file.library = k_library;
        file.machine = by.machine;
        file.sequence = sequence;
        file.seen = seen;
        store.write(Numbered::Changes, by.machine, sequence,
                    seal(change_file_to_json(file), {{k_signed_as_computer, &by.key}}));
    };
    const auto write_snapshot = [&](const Identity& by, const Counts& files) {
        seventhslide::sync::SnapshotIndex index;
        index.library = k_library;
        index.machine = by.machine;
        index.files = files;
        seventhslide::sync::SnapshotName name{by.machine, 0};
        for (const auto& [machine, count] : files) {
            name.files += count;
        }
        store.write_snapshot(name, seal(snapshot_index_to_json(index), {{k_signed_as_computer, &by.key}}));
        return name;
    };
    // How many of Ben's do, once refreshed.
    const auto bens = [&] {
        vouches.refresh();
        seventhslide::sync::Vouches started(store);
        started.refresh();
        const auto m = f.members();
        for (const auto& [machine, member] : m.members) {
            CAPTURE(machine);
            CHECK(vouches.up_to(machine, m) == started.up_to(machine, m));
        }
        return vouches.up_to(ben.machine, m);
    };

    write_file(office, 1, {{ben.machine, 3}});
    write_file(office, 2, {{ben.machine, 1}});
    CHECK(bens() == 3);

    SECTION("a change file let go of")
    {
        store.drop_changes_through(office.machine, 1);
        CHECK(bens() == 1);
        vouches.add(made_on(office.machine, 1, {{ben.machine, 3}}));
        CHECK(bens() == 1);
    }
    SECTION("none is forgotten while the store cannot say")
    {
        store.drop_changes_through(office.machine, 1);
        const auto op = GENERATE(StoreOp::Machines, StoreOp::DroppedThrough, StoreOp::Snapshots);
        {
            const auto unreadable = store.plan().scoped({.ops = {op}, .fault = Fault::Unreadable});
            vouches.refresh();
            REQUIRE(store.plan().fired(unreadable.ids().front()) > 0);
        }
        CHECK(vouches.up_to(ben.machine, f.members()) == 3);
        CHECK(bens() == 1);
    }
    SECTION("a snapshot let go of, once another's that holds as much no longer counts")
    {
        store.drop_changes_through(office.machine, 2);
        CHECK(bens() == 0);
        const auto offices = write_snapshot(office, {{"church", 1}, {ben.machine, 2}});
        write_snapshot(laptop, {{"church", 2}, {ben.machine, 2}});
        CHECK(bens() == 2);
        REQUIRE(store.remove_snapshot(offices));
        CHECK(bens() == 2);
        end_with(f, laptop.machine, {{"church", 1}}, GENERATE(true, false));
        CHECK(bens() == 0);
        // It is back.
        write_snapshot(office, {{"church", 1}, {ben.machine, 2}});
        CHECK(bens() == 2);
    }
}

TEST_CASE("A sync folder's listings say what is there, nothing for what is not, and throw when they cannot",
          "[sync][members]")
{
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    // Nothing there yet: nothing listed.
    CHECK(entry_machines(store).empty());
    CHECK(store.sequences(Numbered::Changes, "church").empty());
    CHECK(store.admin_keys().empty());
    CHECK(store.snapshots().empty());
    CHECK(store.parts().empty());
    CHECK(store.dropped_through("church") == 0);

    store.write_entry({"church", 1, std::string(64, '0')}, "{}");
    store.write(Numbered::Changes, "church", 1, "{}");
    store.write(Numbered::Changes, "church", 2, "{}");
    const auto members = dir.path / "sync" / "members";
    // A link to nothing, or a folder gone as it is listed, is not there.
    std::error_code ec;
    std::filesystem::create_directory_symlink(dir.path / "nowhere", members / "gone", ec);
    CHECK(entry_machines(store) == std::vector<std::string>{"church"});

    // A folder where the list is, as a file: not a list to be read as empty.
    std::filesystem::rename(members, dir.path / "aside");
    seventhslide::test::write_file_bytes(members, "");
    CHECK_THROWS_AS(entry_machines(store), StoreUnreadable);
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
    CHECK_THROWS_WITH(store.entries(), ContainsSubstring((members / "church").string()));
    unlistable.restore();
    seventhslide::test::UnlistableFolder all(members);
    REQUIRE(all.unlistable());
    CHECK_THROWS_AS(entry_machines(store), StoreUnreadable);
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
    const auto entry = f.dir.path / "sync" / "members" / pew.machine
                       / seventhslide::test::entry_file_name(1, entries_of(elsewhere, pew.machine).front().digest);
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
        CHECK(read.ends() == before.ends());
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

namespace {

/// Where ``store`` keeps the entry ``name``.
std::filesystem::path file_of(const FolderStore& store, const seventhslide::sync::EntryName& name)
{
    return store.root() / "members" / name.machine
           / seventhslide::test::entry_file_name(name.sequence, name.digest);
}

std::string kind_of(FolderStore& store, const seventhslide::sync::EntryName& name)
{
    return unseal(store.read_entry(name), "an entry").body.at("kind").get<std::string>();
}

}  // namespace

TEST_CASE("What a library goes on without is told by what it did and whom it was about", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    f.log.remove(xan.machine, f.admin());
    REQUIRE(f.members().find(xan.machine)->removed);
    // The founding, the invite, that withdrawn, and the removal, which rests on the withdrawal.
    const auto names = entries_of(f.store, "church");
    REQUIRE(names.size() == 4);
    REQUIRE(kind_of(f.store, names[2]) == "withdraw");
    REQUIRE(kind_of(f.store, names[3]) == "remove");
    const bool gone = GENERATE(false, true);
    CAPTURE(gone);
    if (gone) {
        std::filesystem::remove(file_of(f.store, names[2]));
    } else {
        seventhslide::test::write_file_bytes(file_of(f.store, names[2]), "{");
    }

    // The app started again: not told, rather than told without the removal.
    FolderStore store(f.dir.path / "sync");
    const auto list = seventhslide::sync::member_list(store, k_library);
    CHECK(list.now() == nullptr);
    CHECK(list.lost());
    CHECK_THROWS_AS(MemberLog(store, f.church, k_library).rename("Office"), StoreUnreadable);

    // Whoever decides to go on hears that the removal of xan is undone by it.
    std::vector<seventhslide::sync::LetGo> expected{{"remove", "church", xan.machine}};
    if (!gone) {
        // Of a damaged one, no more than whose it was.
        expected.insert(expected.begin(), {"", "church", "church"});
    }
    CHECK(seventhslide::sync::set_aside_lost(store, k_library, "church") == expected);
    const auto after = seventhslide::sync::member_list(store, k_library);
    REQUIRE(after.now() != nullptr);
    CHECK_FALSE(after.now()->find(xan.machine)->removed);
    CHECK(seventhslide::sync::set_aside_lost(store, k_library, "church")->empty());
}

TEST_CASE("Where nothing is lost, nothing is set aside: not a join that waits for its library", "[sync][members]")
{
    Founded f;
    seventhslide::test::TempDir dir;
    FolderStore laptop(dir.path / "sync");
    auto joiner = who("laptop");
    join(laptop, joiner, f.invited());
    const auto here = laptop.entries();
    REQUIRE(here.size() == 1);
    const auto gone = seventhslide::sync::set_aside_lost(laptop, k_library, joiner.machine);
    REQUIRE(gone.has_value());
    CHECK(gone->empty());
    CHECK(laptop.entries() == here);
}

TEST_CASE("Whom an entry was about is told as far as it says so", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    MemberLog(f.store, f.church, k_library).rename("Office");
    const auto lost = entries_of(f.store, "church").back();
    // A computer that moves, and one that says it removes no computer there is.
    const auto moved = moving(xan);
    MemberLog(f.store, moved, k_library).move(xan.machine, 0);
    write_entry(f.store, f.church, lost.sequence + 1, seen_in(f.store), "remove",
                {{"target", 5}, {"held", json::object()}}, {{k_signed_as_admin, &f.admin()}});
    std::filesystem::remove(file_of(f.store, lost));
    FolderStore store(f.dir.path / "sync");
    const std::vector<seventhslide::sync::LetGo> expected{{"remove", "church", "church"},
                                                          {"move", moved.machine, xan.machine}};
    auto told = seventhslide::sync::set_aside_lost(store, k_library, "church");
    REQUIRE(told.has_value());
    std::ranges::sort(*told, std::greater(), &seventhslide::sync::LetGo::kind);
    CHECK(*told == expected);
    CHECK_FALSE(read_members(store, k_library).find(xan.machine)->removed);
}

TEST_CASE("A library is not gone on with where nothing would be left that this computer came in by", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    const bool founding = GENERATE(true, false);
    CAPTURE(founding);
    const auto first = entries_of(f.store, founding ? "church" : xan.machine, 1);
    REQUIRE(first.size() == 1);
    seventhslide::test::write_file_bytes(file_of(f.store, first.front()), "{");
    FolderStore store(f.dir.path / "sync");
    REQUIRE(seventhslide::sync::member_list(store, k_library).lost());
    const auto here = store.entries();
    CHECK_FALSE(seventhslide::sync::set_aside_lost(store, k_library, xan.machine).has_value());
    CHECK(store.entries() == here);
    // The one that founded it goes on without the join of another.
    CHECK(seventhslide::sync::set_aside_lost(store, k_library, "church").has_value() == !founding);
}

TEST_CASE("A damaged entry stays until the good one is in its place", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    f.log.remove(xan.machine, f.admin());
    const auto removal = entries_of(f.store, "church").back();
    const auto text = f.store.read_entry(removal);
    seventhslide::test::write_file_bytes(file_of(f.store, removal), "{");
    seventhslide::test::FaultStore store(f.dir.path / "sync");
    REQUIRE(seventhslide::sync::member_list(store, k_library).lost());
    store.plan().add({.ops = {seventhslide::test::StoreOp::Write},
                      .under = "members/",
                      .times = 1,
                      .fault = seventhslide::test::Fault::WriteFails});
    seventhslide::sync::EntryGate gate(store, k_library, "church");
    gate.check(removal.digest, text);
    CHECK_THROWS(gate.keep());
    // Not told without the removal.
    CHECK(seventhslide::sync::member_list(store, k_library).now() == nullptr);
    gate.check(removal.digest, text);
    gate.keep();
    CHECK(read_members(store, k_library).find(xan.machine)->removed);
    CHECK(f.store.read_entry(removal) == text);
}

TEST_CASE("A list that a newer SeventhSlide wrote part of can't be read, and none of it is lost", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    const auto text = f.store.read_entry(entries_of(f.store, "church").back());
    auto body = unseal(text, "an entry").body;
    const bool envelope = GENERATE(false, true);
    CAPTURE(envelope);
    body["format"] = seventhslide::sync::k_member_format + (envelope ? 0 : 1);
    body["sequence"] = body.at("sequence").get<int>() + 1;
    body["seen"] = f.members().ends;
    auto newer = seventhslide::sync::seal_entry(body, {{seventhslide::sync::k_signed_as_computer, &f.church.key}});
    if (envelope) {
        const auto line = newer.find('\n');
        auto head = json::parse(newer.substr(0, line));
        head["format"] = seventhslide::sync::k_envelope_format + 1;
        newer = head.dump() + newer.substr(line);
    }
    keep_entry(f.store, newer);
    FolderStore store(f.dir.path / "sync");
    const auto list = seventhslide::sync::member_list(store, k_library);
    CHECK(list.now() == nullptr);
    CHECK_FALSE(list.lost());
    CHECK_THAT(list.unreadable(), ContainsSubstring("update SeventhSlide on this computer"));
    CHECK_THROWS_AS(seventhslide::sync::set_aside_lost(store, k_library, "church"), StoreUnreadable);
}

TEST_CASE("What a library went on without comes back with whoever has it, beside what was written since",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    f.log.remove(xan.machine, f.admin());
    seventhslide::test::TempDir dir;
    FolderStore elsewhere(dir.path / "sync");
    copy_member_entries(f.store, elsewhere);
    const auto lost = entries_of(f.store, "church")[2];
    std::filesystem::remove(file_of(f.store, lost));
    FolderStore store(f.dir.path / "sync");
    REQUIRE(seventhslide::sync::set_aside_lost(store, k_library, "church")->size() == 1);

    // Its next entry has the number of the lost one.
    MemberLog(store, f.church, k_library).rename("Office");
    REQUIRE(entries_of(store, "church").back().sequence == lost.sequence);
    take_entries(elsewhere, store);
    take_entries(store, elsewhere);
    CHECK(entries_of(store, "church", lost.sequence).size() == 2);
    CHECK(entries_of(elsewhere, "church", lost.sequence).size() == 2);
    const auto list = read_members(store, k_library);
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.find(xan.machine)->removed);
    CHECK(list.find("church")->name == "Office");
    CHECK(said(read_members(elsewhere, k_library)) == said(list));
    // And the one after both comes after both.
    MemberLog(store, f.church, k_library).rename("Hall");
    CHECK(entries_of(store, "church").back().sequence == 5);
    CHECK(read_members(store, k_library).find("church")->name == "Hall");
    CHECK(read_members(store, k_library).ends.size() == 1);
    check_everywhere(store);
}

TEST_CASE("What an admin did to a computer holds whichever of its first entries they had heard of, its disk put back "
          "between the two",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    const auto invite = f.invited();
    const bool moved = GENERATE(false, true);
    const bool heard_first = GENERATE(false, true);
    const std::string what = GENERATE(std::string("remove"), std::string("withdraw"), std::string("viewer"));
    CAPTURE(moved, heard_first, what);
    if (moved) {
        join(f.store, xan, invite);
    }
    const auto before = f.store.entries();
    seventhslide::test::TempDir dir;
    // It comes in, under the same machine id each time.
    const auto come_in = [&](FolderStore& store, const std::string& name) {
        auto as = xan;
        as.computer = name;
        if (moved) {
            as = moving(as);
            MemberLog(store, as, k_library).move(xan.machine, 0);
        } else {
            join(store, as, invite);
        }
        return as.machine;
    };
    // Its other entry: the one heard of has the lower digest, or the higher.
    std::unique_ptr<FolderStore> other;
    std::string machine;
    std::string there;
    for (int n = 0; !other; ++n) {
        auto store = std::make_unique<FolderStore>(dir.path / std::to_string(n));
        for (const auto& name : before) {
            store->write_entry(name, f.store.read_entry(name));
        }
        machine = come_in(*store, "xan " + std::to_string(n));
        there = entry_digest(*store, machine, 1);
        if ((there > std::string(64, '8')) == heard_first) {
            other = std::move(store);
        }
    }
    std::string here;
    for (int n = 0; here.empty(); ++n) {
        come_in(f.store, "xan as heard of " + std::to_string(n));
        here = entry_digest(f.store, machine, 1);
        if ((here < there) != heard_first) {
            set_entry_aside(f.store, machine, 1);
            here.clear();
        }
    }
    if (what == "remove") {
        f.log.remove(machine, f.admin());
    } else if (what == "withdraw") {
        f.log.withdraw_invite(invite.invite.id, f.admin());
    } else {
        f.log.set_role(machine, Role::Viewer, f.admin());
    }
    const auto as_left = *f.members().find(machine);

    take_entries(*other, f.store);
    take_entries(f.store, *other);
    CHECK(entries_of(f.store, machine, 1).size() == 2);
    const auto list = f.members();
    INFO(describe(list));
    const auto* now = list.find(machine);
    REQUIRE(now != nullptr);
    CHECK(now->removed == as_left.removed);
    CHECK(now->role == as_left.role);
    CHECK(now->removed == (what == "remove"));
    CHECK(now->role == (what == "viewer" ? Role::Viewer : Role::Editor));
    CHECK(said(read_members(*other, k_library)) == said(list));
    check_everywhere(f.store);
}

TEST_CASE("Of a computer that moved twice to one id, neither time knowing of the other, no more files count than "
          "each says",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    const auto church = entry_numbers(f.store, "church").back();
    const auto [first, second] = GENERATE(table<std::int64_t, std::int64_t>({{5, 1000}, {1000, 5}}));
    CAPTURE(first, second);
    const bool leaves = GENERATE(false, true);
    write_move(f.store, xan, {{xan.machine, 1}}, first);
    if (leaves) {
        MemberLog(f.store, moving(xan), k_library).leave();
    }
    write_move(f.store, xan, {{xan.machine, 1}, {"church", church}}, second);
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.find(xan.machine)->removed);
    CHECK(list.counted(xan.machine) == 5);
    CHECK(list.find(moving(xan).machine)->removed == leaves);
    check_everywhere(f.store);
}

TEST_CASE("Of a computer that moved twice to one id, as many files count for one who joins it again as it said, "
          "whichever of the moves its invite had seen",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    const auto came_in = entries_of(f.store, xan.machine, 1).front().digest;
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    const auto renamed = entries_of(f.store, "church").back().digest;
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "sync");
    copy_member_entries(f.store, other);
    write_move(f.store, xan, json::array({came_in}), 5);
    // Whoever invites it again had two of its files, and the move placed second.
    write_move(other, xan, {came_in, renamed}, 5);
    for (int n = 1; n <= 2; ++n) {
        other.write(Numbered::Changes, xan.machine, n, "{}");
    }
    const auto invite =
        read_invite(MemberLog(other, f.church, k_library).invite(Role::Editor, k_expires, f.admin()));
    auto again = xan;
    join_by_hand(other, again, invite, seen_in(other));
    CHECK(read_members(other, k_library).counted(xan.machine) == 5);
    take_entries(other, f.store);
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.counted(xan.machine) == 5);
    check_everywhere(f.store);
}

TEST_CASE("An id whose place a join again took is off the list also where it comes to count only later",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto ben = who("ben");
    f.admit(ada);
    f.admit(ben);
    const auto first = f.invited();
    seventhslide::test::TempDir dir;
    FolderStore at_ada(dir.path / "ada");
    FolderStore at_ben(dir.path / "ben");
    copy_member_entries(f.store, at_ada);
    copy_member_entries(f.store, at_ben);
    for (int i = 0; i < 4; ++i) {
        rename_often(at_ben, ben);
    }
    // Xan joins by an invite, having seen it withdrawn: that does not count, though the
    // withdrawal doesn't either in the end.
    MemberLog(at_ada, ada, k_library).withdraw_invite(first.invite.id, f.admin());
    const auto key = who("xan");
    auto xan = key;
    join_by_hand(at_ada, xan, first, seen_in(at_ada));
    f.log.remove(ada.machine, f.admin());
    take_entries(at_ada, f.store);
    REQUIRE(f.members().find(xan.machine) == nullptr);
    // Then by another, and by the first once more as if before.
    auto now = key;
    join_by_hand(f.store, now, f.invited(), seen_in(f.store));
    auto seen = first.invite.seen;
    const bool later = GENERATE(true, false);
    CAPTURE(later);
    if (later) {
        take_entries(at_ben, f.store);
        seen.push_back(entries_of(at_ben, ben.machine).back().digest);
    }
    auto again = key;
    join_by_hand(f.store, again, first, seen);
    REQUIRE(again.machine == xan.machine);

    const auto list = f.members();
    INFO(describe(list));
    REQUIRE(list.find(xan.machine) != nullptr);
    CHECK(list.find(xan.machine)->removed);
    CHECK(list.counted(xan.machine) == 0);
    CHECK_FALSE(list.find(now.machine)->removed);
    // Nor does it move on from there.
    write_move(f.store, xan, seen_in(f.store));
    CHECK(f.members().on_list(key.key.public_key()).size() == 1);
    check_everywhere(f.store);
}

TEST_CASE("What an admin did to a computer that joined twice by one invite holds whichever of its joins counts",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto cyd = who("cyd");
    f.admit(ada);
    f.admit(cyd);
    const auto from = GENERATE(Role::Viewer, Role::Editor);
    // The second join is placed after what ada does, or before it.
    const bool later = GENERATE(true, false);
    CAPTURE(seventhslide::sync::role_name(from), later);
    const auto to = from == Role::Editor ? Role::Viewer : Role::Editor;
    const auto invite = f.invited(from);
    seventhslide::test::TempDir dir;
    FolderStore at_cyd(dir.path / "sync");
    copy_member_entries(f.store, at_cyd);
    const auto key = who("xan");
    auto xan = key;
    join_by_hand(f.store, xan, invite);
    // An app withdraws the invites of one it makes a viewer: that would cancel both joins.
    write_entry(f.store, ada, 2, seen_in(f.store), "role",
                {{"target", xan.machine}, {"role", seventhslide::sync::role_name(to)}, {"held", json::object()}},
                {{k_signed_as_admin, &f.admin()}});
    REQUIRE(f.members().find(xan.machine)->role == to);

    // As if before it joins once more, and cyd, who has only that join, withdraws the invite.
    for (const auto* name : {"Office", "Church", "Hall", "Cellar", "Yard"}) {
        MemberLog(at_cyd, cyd, k_library).rename(name);
    }
    auto fields = seventhslide::test::join_fields(xan, invite);
    fields["computer"]["name"] = "Xan once more";
    write_entry(at_cyd, xan, 1, later ? seen_in(at_cyd) : json(invite.invite.seen), "join", fields,
                {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    write_entry(at_cyd, cyd, static_cast<std::int64_t>(entry_numbers(at_cyd, cyd.machine).back()) + 1, seen_in(at_cyd),
                "withdraw", {{"invite", invite.invite.id}}, {{k_signed_as_admin, &f.admin()}});
    take_entries(at_cyd, f.store);

    const auto list = f.members();
    INFO(describe(list));
    REQUIRE(list.refused.size() == 1);
    CHECK(refused_for(list, xan.machine, "withdrawn"));
    REQUIRE(list.find(xan.machine) != nullptr);
    CHECK_FALSE(list.find(xan.machine)->removed);
    CHECK(list.find(xan.machine)->role == to);
    CHECK((list.counted(xan.machine) == 0) == (to == Role::Viewer));
    // What it does as an admin counts as that says.
    write_entry(f.store, xan, 2, seen_in(f.store), "limit", {{"bytes", 5000}}, {{k_signed_as_admin, &f.admin()}});
    CHECK((f.members().size_limit == 5000) == (to == Role::Editor));
    check_everywhere(f.store);
}

TEST_CASE("A computer none of whose joins counts is not on the list, wherever they are placed, and nothing done to it "
          "has an effect",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto cyd = who("cyd");
    f.admit(ada);
    f.admit(cyd);
    const auto invite = f.invited(Role::Viewer);
    seventhslide::test::TempDir dir;
    FolderStore at_cyd(dir.path / "sync");
    copy_member_entries(f.store, at_cyd);
    const auto key = who("xan");
    auto xan = key;
    join_by_hand(f.store, xan, invite);
    MemberLog(f.store, ada, k_library).set_role(xan.machine, Role::Editor, f.admin());
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    auto again = key;
    const auto last = entries_of(f.store, "church").back().digest;
    MemberLog(at_cyd, cyd, k_library).withdraw_invite(invite.invite.id, f.admin());
    take_entries(at_cyd, f.store);
    // It saw what follows ada's change, and so that too: its invite was used already.
    join_by_hand(f.store, again, invite, json::array({last}));

    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.find(xan.machine) == nullptr);
    CHECK(list.never_on.contains(xan.machine));
    CHECK(list.counted(xan.machine) == 0);
    CHECK(refused_for(list, ada.machine, "of no effect"));
    write_entry(f.store, xan, 2, seen_in(f.store), "limit", {{"bytes", 5000}}, {{k_signed_as_admin, &f.admin()}});
    CHECK(f.members().size_limit == 0);
    check_everywhere(f.store);
}

TEST_CASE("By a join as if before that does not count, a computer has no more than by the one that does",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto xan = who("xan");
    auto viv = who("viv");
    f.admit(ada);
    f.admit(xan);
    f.admit(viv, Role::Viewer);
    const auto invite = f.invited();
    const auto start = f.members().ends;
    // Ada withdraws the invite, and that is cancelled by her removal. What xan writes having
    // seen the one but not the other never counts, and comes in before all that follows.
    MemberLog(f.store, ada, k_library).withdraw_invite(invite.invite.id, f.admin());
    const auto withdrawn = entries_of(f.store, ada.machine).back().digest;
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "sync");
    copy_member_entries(f.store, other);
    const auto key = xan;
    auto early = key;
    join_by_hand(other, early, invite, json::array({withdrawn}));
    take_entries(other, f.store);
    REQUIRE(f.members().find(early.machine) == nullptr);
    CHECK(f.members().never_on.contains(early.machine));

    // Without that join, and with it: a removal, a promotion, and then the join that counts.
    std::map<bool, std::string> said;
    std::map<bool, std::int64_t> files;
    for (const bool with : {false, true}) {
        FolderStore store(dir.path / (with ? "with" : "without"));
        for (const auto& name : f.store.entries()) {
            if (with || name.machine != early.machine) {
                store.write_entry(name, f.store.read_entry(name));
            }
        }
        write_entry(store, f.church, static_cast<std::int64_t>(entry_numbers(store, "church").back()) + 1, start,
                    "remove", {{"target", ada.machine}, {"held", json::object()}}, {{k_signed_as_admin, &f.admin()}});
        const auto removal = entries_of(store, "church").back().digest;
        write_entry(store, f.church, static_cast<std::int64_t>(entry_numbers(store, "church").back()) + 1,
                    json::array({removal}), "role", {{"target", viv.machine}, {"role", "editor"}},
                    {{k_signed_as_admin, &f.admin()}});
        const auto promotion = entries_of(store, "church").back().digest;
        auto now = key;
        join_by_hand(store, now, invite, json::array({promotion}));
        const auto list = read_members(store, k_library);
        INFO(describe(list));
        CAPTURE(with);
        REQUIRE(list.find(now.machine) != nullptr);
        CHECK_FALSE(list.find(now.machine)->removed);
        CHECK(list.find(now.machine)->role == Role::Editor);
        CHECK(list.find(ada.machine)->removed);
        CHECK(list.find(viv.machine)->role == Role::Editor);
        for (const auto& [machine, member] : list.members) {
            said[with] += machine + (member.removed ? " off " : " on ") + std::to_string(list.counted(machine)) + "\n";
        }
        files[with] = list.counted(xan.machine);
        check_everywhere(store);
    }
    CHECK(said[true] == said[false]);
    CHECK(files[true] <= files[false]);
}

TEST_CASE("Of a computer that moved without that counting, and once more so that it does, a join again does as with "
          "any other",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    auto ben = who("ben");
    auto xan = who("xan");
    f.admit(ada);
    f.admit(ben);
    f.admit(xan);
    const auto came_in = entries_of(f.store, xan.machine, 1).front().digest;
    // Whoever invites it again has not seen it move, but says that they had files of that id.
    auto invite = f.invited().invite;
    const auto secret = SigningKey::generate();
    invite.proof = secret.public_key();
    invite.files[moving(xan).machine] = 4;
    const auto invited = read_invite(json{{"invite", seal(invite.to_json(), {{k_signed_as_admin, &f.admin()}})},
                                          {"secret", seventhslide::crypto::to_base64(secret.seed())}}
                                         .dump());
    seventhslide::test::TempDir dir;
    FolderStore at_ada(dir.path / "ada");
    FolderStore at_ben(dir.path / "ben");
    copy_member_entries(f.store, at_ada);
    copy_member_entries(f.store, at_ben);
    for (int i = 0; i < 4; ++i) {
        rename_often(at_ben, ben);
    }
    // It moves having seen itself removed, and that removal doesn't count in the end.
    MemberLog(at_ada, ada, k_library).remove(xan.machine, f.admin());
    write_move(at_ada, xan, seen_in(at_ada));
    const auto moved = moving(xan);
    const auto move = entries_of(at_ada, moved.machine, 1).front().digest;
    f.log.remove(ada.machine, f.admin());
    rename_often(f.store, f.church);  // what has seen these is placed after that move
    take_entries(at_ada, f.store);
    REQUIRE(f.members().find(moved.machine) == nullptr);

    // It joins again, having seen that move or not, and then moves as if before.
    const bool saw = GENERATE(true, false);
    CAPTURE(saw);
    auto now = xan;
    join_by_hand(f.store, now, invited,
                 json::array({saw ? move : entries_of(f.store, "church").back().digest}));
    take_entries(at_ben, f.store);
    write_move(f.store, xan, {came_in, entries_of(at_ben, ben.machine).back().digest});

    auto list = f.members();
    INFO(describe(list));
    REQUIRE(list.find(moved.machine) != nullptr);
    CHECK(list.find(xan.machine)->removed);
    CHECK_FALSE(list.find(now.machine)->removed);
    CHECK(list.find(moved.machine)->removed == !saw);
    CHECK((list.counted(moved.machine) == 0) == !saw);
    // What it writes there counts if it is on the list.
    write_entry(f.store, moved, 2, seen_in(f.store), "name", {{"name", "x"}}, {});
    CHECK(refused_for(f.members(), moved.machine, "had been removed") == !saw);
    check_everywhere(f.store);
}

TEST_CASE("A computer that joined by two invites with one secret holds the admin key as the join that counts says",
          "[sync][members]")
{
    Founded f;
    auto ada = who("ada");
    f.admit(ada);
    const auto role = GENERATE(Role::Viewer, Role::Editor);
    CAPTURE(seventhslide::sync::role_name(role));
    // No app makes a second invite with the secret of another: an admin with one of its own can.
    const auto with_secret = SigningKey::generate();
    const auto invited = [&](Role as) {
        auto invite = f.invited(as).invite;
        invite.proof = with_secret.public_key();
        return read_invite(json{{"invite", seal(invite.to_json(), {{k_signed_as_admin, &f.admin()}})},
                                {"secret", seventhslide::crypto::to_base64(with_secret.seed())}}
                               .dump());
    };
    const auto counts = invited(role);
    const auto does_not = invited(role == Role::Viewer ? Role::Editor : Role::Viewer);
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    const auto renamed = seen_in(f.store);
    // The first of its joins was written having seen its invite withdrawn.
    write_entry(f.store, ada, 2, does_not.invite.seen, "withdraw", {{"invite", does_not.invite.id}},
                {{k_signed_as_admin, &f.admin()}});
    const auto key = who("xan");
    auto xan = key;
    auto seen = does_not.invite.seen;
    seen.push_back(entries_of(f.store, ada.machine, 2).front().digest);
    join_by_hand(f.store, xan, does_not, seen);
    REQUIRE(f.members().find(xan.machine) == nullptr);
    auto same = key;
    join_by_hand(f.store, same, counts, renamed);
    REQUIRE(same.machine == xan.machine);
    REQUIRE(f.members().find(xan.machine)->role == role);

    write_entry(f.store, xan, 2, seen_in(f.store), "remove", {{"target", ada.machine}, {"held", json::object()}},
                {{k_signed_as_admin, &f.admin()}});
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.find(ada.machine)->removed == (role == Role::Editor));
    CHECK(refused_for(list, xan.machine, "written by a computer that may not") == (role == Role::Viewer));
    check_everywhere(f.store);
}

TEST_CASE("Of a computer that left, what it says of itself a second time as if before has no more files count, and "
          "puts it back under no id",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    const auto came_in = entries_of(f.store, xan.machine, 1).front().digest;
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    const auto names = entry_numbers(f.store, "church");
    const auto said_by_church = [&](std::size_t back) {
        return entries_of(f.store, "church", names.at(names.size() - back)).front().digest;
    };
    const auto kept = GENERATE(0, 3);
    write_entry(f.store, xan, 2, {came_in, said_by_church(3)}, "leave", {{"files_kept", kept}}, {});
    const auto left = f.members();
    REQUIRE(left.find(xan.machine)->removed);
    REQUIRE(left.counted(xan.machine) == kept);

    const auto kind = GENERATE(as<std::string>{}, "leave", "move", "name", "addresses", "seen");
    // Placed before the leave there is, or after it: it has seen that in neither.
    const bool later = GENERATE(false, true);
    CAPTURE(kind, later, kept);
    const auto seen = later ? json{came_in, said_by_church(1)} : json::array({came_in});
    if (kind == "move") {
        write_move(f.store, xan, seen, 1000);
    } else {
        const std::map<std::string, json> says{{"leave", {{"files_kept", 1000}}},
                                               {"name", {{"name", "Church PC"}}},
                                               {"addresses", {{"addresses", json::array({"203.0.113.9:8766"})}}},
                                               {"seen", json::object()}};
        write_entry(f.store, xan, 2, seen, kind, says.at(kind), {});
    }
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.on_list(xan.key.public_key()).empty());
    CHECK(list.counted(xan.machine) == kept);
    CHECK(list.counted(moving(xan).machine) == 0);
    check_everywhere(f.store);
}

TEST_CASE("Of a computer made a viewer, no more files count by what it says of itself as if before", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    const std::vector<std::string> came_in{entries_of(f.store, xan.machine, 1).front().digest};
    f.wrote(xan.machine, 3);
    // Placed after what it writes as if before, or before that.
    const bool later = GENERATE(true, false);
    const auto kind = GENERATE(as<std::string>{}, "leave", "move");
    CAPTURE(kind, later);
    f.log.rename("Office");
    f.log.rename("Church");
    auto seen = came_in;
    if (!later) {
        // As many entries on as there are here now, and more.
        for (int n = 2; n < 8; ++n) {
            write_entry(f.store, xan, n, seen, "name", {{"name", "x"}}, {});
            seen = {entries_of(f.store, xan.machine, n).front().digest};
        }
    }
    FolderStore& store = f.store;
    f.log.set_role(xan.machine, Role::Viewer, f.admin());
    REQUIRE(f.members().counted(xan.machine) == 3);
    if (kind == "move") {
        write_move(store, xan, seen, 1000);
    } else {
        write_entry(store, xan, later ? 2 : 8, seen, "leave", {{"files_kept", 1000}}, {});
    }
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.counted(xan.machine) == 3);
    CHECK(list.counted(moving(xan).machine) == 0);
    check_everywhere(f.store);
}

TEST_CASE("A computer that joined twice by one invite stays on the list under no id that either join takes the "
          "place of",
          "[sync][members]")
{
    Founded f;
    const auto role = GENERATE(Role::Viewer, Role::Editor);
    const bool leaves = GENERATE(false, true);
    // Its second join is placed before the one there is, or after it.
    const bool later = GENERATE(false, true);
    CAPTURE(seventhslide::sync::role_name(role), leaves, later);
    auto had = who("xan");
    f.admit(had);
    const auto invite = f.invited(role);
    for (const auto* name : {"Office", "Church", "Hall"}) {
        f.log.rename(name);
    }
    const auto renamed = entries_of(f.store, "church", entry_numbers(f.store, "church").back()).front().digest;
    auto xan = had;
    join_by_hand(f.store, xan, invite, later ? json(invite.invite.seen) : seen_in(f.store));
    if (leaves) {
        MemberLog(f.store, xan, k_library).leave();
    }
    const auto before = f.members();
    REQUIRE(before.find(had.machine)->removed);
    REQUIRE(before.find(xan.machine)->removed == leaves);

    // As if before: it moved on from the id it had, and joined having seen that.
    auto had_seen = std::vector{entries_of(f.store, had.machine, 1).front().digest};
    if (later) {
        had_seen.push_back(renamed);
    }
    write_move(f.store, had, had_seen, 1000);
    const auto moved = moving(had);
    auto seen = invite.invite.seen;
    seen.push_back(entries_of(f.store, moved.machine, 1).front().digest);
    auto again = had;
    join_by_hand(f.store, again, invite, seen);
    REQUIRE(again.machine == xan.machine);
    REQUIRE(entries_of(f.store, xan.machine, 1).size() == 2);

    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.refused.empty());
    CHECK(list.find(had.machine)->removed);
    CHECK(list.find(moved.machine)->removed);
    CHECK(list.find(xan.machine)->removed == leaves);
    CHECK(list.find(xan.machine)->role == role);
    CHECK(list.counted(had.machine) == before.counted(had.machine));
    CHECK(list.counted(moved.machine) == 0);
    // Nor does what it writes there count, having seen both.
    write_entry(f.store, moved, 2, seen_in(f.store), "name", {{"name", "x"}}, {});
    CHECK(refused_for(f.members(), moved.machine, "had been removed"));
    check_everywhere(f.store);
}

TEST_CASE("What a computer writes under an id it moved on to apart from its join again does not count once it had "
          "seen that join",
          "[sync][members]")
{
    Founded f;
    const auto had = [&] {
        auto xan = who("xan");
        f.admit(xan);
        return xan;
    }();
    auto xan = had;
    join_by_hand(f.store, xan, f.invited(Role::Viewer), seen_in(f.store));
    write_move(f.store, had, {{had.machine, 1}});
    const auto moved = moving(had);
    REQUIRE(f.members().find(moved.machine)->removed);
    const auto moves = GENERATE(false, true);
    if (moves) {
        write_move(f.store, moved, seen_in(f.store));
    } else {
        write_entry(f.store, moved, 2, seen_in(f.store), "limit", {{"bytes", 5000}},
                    {{seventhslide::sync::k_signed_as_admin, &f.admin()}});
    }
    const auto list = f.members();
    INFO(describe(list));
    CHECK(refused_for(list, (moves ? moving(moved) : moved).machine, moves ? "off the list" : "had been removed"));
    CHECK(list.size_limit != 5000);
    check_everywhere(f.store);
}

TEST_CASE("A computer that joins again takes the place of the id it had, whichever entry that came in by its invite "
          "had seen",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    const auto invite = f.invited();
    f.log.rename("Office");
    join_by_hand(f.store, xan, invite, seen_in(f.store));
    // Before its disk was put back it had joined by that code already, as nobody heard.
    seventhslide::test::TempDir dir;
    FolderStore other(dir.path / "sync");
    for (const auto& name : f.store.entries()) {
        if (name.machine != xan.machine) {
            other.write_entry(name, f.store.read_entry(name));
        }
    }
    auto before = xan;
    join_by_hand(other, before, invite);
    REQUIRE(before.machine == xan.machine);
    auto again = xan;
    f.admit(again);
    REQUIRE(again.machine != xan.machine);
    take_entries(other, f.store);
    REQUIRE(entries_of(f.store, xan.machine, 1).size() == 2);
    const auto list = f.members();
    INFO(describe(list));
    CHECK(list.find(xan.machine)->removed);
    CHECK_FALSE(list.find(again.machine)->removed);
    check_everywhere(f.store);
}

TEST_CASE("An entry is read in the one form that an honest one has", "[sync][members]")
{
    using seventhslide::sync::DamagedFile;
    using seventhslide::sync::seal_entry;
    Founded f;
    auto pew = who("pew");
    f.log.rename("Office");
    f.admit(pew, Role::Viewer);
    const auto ends = seen_in(f.store).get<std::vector<std::string>>();
    const json good{{"format", seventhslide::sync::k_member_format},
                    {"library", k_library},
                    {"machine", pew.machine},
                    {"sequence", 2},
                    {"seen", ends},
                    {"time", "2026-01-01T00:00:00Z"},
                    {"kind", "name"},
                    {"name", "Pew"}};
    const auto with = [&](const char* field, json value) {
        auto body = good;
        body[field] = std::move(value);
        return seal_entry(body, {{k_signed_as_computer, &pew.key}});
    };
    CHECK_NOTHROW(offer(f.store, with("name", "Pew")));
    CHECK_THROWS_WITH(offer(f.store, with("library", std::string(32, 'a'))), ContainsSubstring("another library"));
    CHECK_THROWS_WITH(offer(f.store, with("machine", "../pew")), ContainsSubstring("from no computer"));
    CHECK_THROWS_WITH(offer(f.store, with("seen", json::array())), ContainsSubstring("rests on no other"));
    CHECK_THROWS_WITH(offer(f.store, with("seen", {"church:1"})), ContainsSubstring("by no digest, or twice"));
    CHECK_THROWS_WITH(offer(f.store, with("seen", {ends.front(), ends.front()})),
                      ContainsSubstring("by no digest, or twice"));
    std::vector<std::string> many;
    for (int n = 0; n < 101; ++n) {
        many.push_back(seventhslide::crypto::sha256_hex(std::to_string(n)));
    }
    CHECK_THROWS_WITH(offer(f.store, with("seen", many)), ContainsSubstring("as an entry does"));
    // Its number is the next after one of its own that it names.
    CHECK_THROWS_WITH(offer(f.store, with("sequence", 3)), ContainsSubstring("names no entry before it"));

    const auto text = with("name", "Pew");
    const auto line = text.find('\n');
    CHECK_THROWS_AS(offer(f.store, "{ " + text.substr(1)), DamagedFile);
    // One thing said twice, and signed as it is.
    auto twice = text.substr(line + 1);
    twice.insert(1, R"("kind":"name",)");
    auto head = json::parse(text.substr(0, line));
    head.at("signatures")[0]["signature"] = seventhslide::crypto::to_base64(pew.key.sign(twice));
    CHECK_THROWS_WITH(offer(f.store, head.dump() + "\n" + twice), ContainsSubstring("says each thing once"));
    // A join names all that its invite does.
    const auto invite = f.invited();
    const auto zoe = joining(who("zoe"), invite);
    auto body = good;
    body.update(seventhslide::test::join_fields(zoe, invite));
    body.erase("name");
    body["machine"] = zoe.machine;
    body["sequence"] = 1;
    body["kind"] = "join";
    body["seen"] = {invite.invite.founding};
    const auto join = [&] {
        return seal_entry(body, {{k_signed_as_computer, &zoe.key},
                                 {seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    };
    CHECK_THROWS_WITH(offer(f.store, join()), ContainsSubstring("does not name what its invite does"));
    body["seen"] = invite.invite.seen;
    CHECK_NOTHROW(offer(f.store, join()));
}

TEST_CASE("The founding is let in where something here says which it is, and there alone", "[sync][members]")
{
    Founded f;
    f.log.set_size_limit(1'000'000'000, f.admin());
    const auto name = entries_of(f.store, "church", 1).front();
    const auto text = f.store.read_entry(name);
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    std::string machine = "church";
    SECTION("its own damaged file")
    {
        store.write_entry(name, "{");
    }
    SECTION("an entry that names it")
    {
        const auto next = entries_of(f.store, "church", 2).front();
        store.write_entry(next, f.store.read_entry(next));
    }
    SECTION("the invite of this computer's own join, which names later ones")
    {
        const auto invite = f.invited();
        REQUIRE(invite.invite.seen != std::vector{name.digest});
        auto pew = joining(who("pew"), invite);
        MemberLog(store, pew, k_library).join(invite);
        machine = pew.machine;
        CHECK_THROWS_AS(offer(store, text, "church"), seventhslide::sync::NotYet);
    }
    CHECK_NOTHROW(offer(store, text, machine));
    FolderStore none(dir.path / "none");
    CHECK_THROWS_AS(offer(none, text, machine), seventhslide::sync::NotYet);
}

TEST_CASE("However many entries were made apart, any written next names a hundred at most, and has seen them all",
          "[sync][members]")
{
    seventhslide::test::ensure_qt_application();
    EntryStore store;
    const auto church = who("church");
    MemberLog log(store, church, k_library);
    const auto admin = log.found(k_passphrase, k_quick).admin;
    const auto invite = read_invite(log.invite(Role::Editor, k_expires, admin));
    std::vector<std::string> joined;
    for (int n = 0; n < 1500; ++n) {
        auto one = who("one");
        join_by_hand(store, one, invite);
        joined.push_back(one.machine);
    }
    // Each by itself after the invite's founding, and the entry that says the invite.
    REQUIRE(read_members(store, k_library).ends.size() == 1501);
    const auto next = GENERATE(std::string("name"), std::string("invite"));
    if (next == "name") {
        log.rename("Office");
    } else {
        CHECK(read_invite(log.invite(Role::Editor, k_expires, admin)).invite.seen.size() <= 100);
    }
    int only_naming = 0;
    for (const auto& name : entries_of(store, "church")) {
        const auto body = unseal(store.read_entry(name), "an entry").body;
        const bool names = body.at("kind") == "seen";
        only_naming += names ? 1 : 0;
        CHECK(body.at("seen").size() <= (names ? 1000U : 100U));
    }
    CHECK(only_naming == 2);
    // One removed after that is removed by who had seen it.
    log.remove(joined.front(), admin);
    const auto list = read_members(store, k_library);
    INFO(describe(list).substr(0, 1000));
    CHECK(list.ends.size() == 1);
    CHECK(list.refused.empty());
    CHECK(list.find(joined.front())->removed);
    CHECK_FALSE(list.find(joined.back())->removed);
}

TEST_CASE("Nobody founds a library a second time by an entry that names a founding of theirs", "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan, Role::Viewer);
    // Under a lower machine id than the church's, or a higher.
    const auto id = GENERATE(std::string(32, '0'), std::string(32, 'f'));
    seventhslide::test::TempDir dir;
    FolderStore own(dir.path / "sync");
    auto founder = who("xan");
    founder.machine = id;
    MemberLog theirs(own, founder, k_library);
    const auto founded = theirs.found("xan's own password", k_quick);
    const auto founding = entry_text(own, id, 1);
    auto as = who("xan");
    join(own, as, read_invite(theirs.invite(Role::Editor, k_expires, founded.admin)));
    const auto join_text = entry_text(own, as.machine, 1);
    // Its join by it is another library's; the founding is none of this one's.
    CHECK_THROWS_AS(offer(f.store, join_text), seventhslide::sync::NotYet);
    CHECK_THROWS_WITH(offer(f.store, founding), ContainsSubstring("founded already"));
    // Nor where the founding here is damaged.
    const auto church = entries_of(f.store, "church", 1).front();
    const auto text = f.store.read_entry(church);
    seventhslide::test::write_file_bytes(file_of(f.store, church), "{");
    FolderStore started(f.dir.path / "sync");
    REQUIRE(seventhslide::sync::member_list(started, k_library).lost());
    CHECK_THROWS_AS(offer(started, founding), seventhslide::sync::NotYet);
    seventhslide::sync::EntryGate gate(started, k_library, "church");
    gate.check(church.digest, text);
    gate.keep();
    CHECK_FALSE(seventhslide::sync::member_list(started, k_library).lost());
    CHECK(read_members(started, k_library).founding == church.digest);
}

TEST_CASE("An entry of a later format is refused by itself, and stops nothing", "[sync][members]")
{
    Founded f;
    auto pew = who("pew");
    f.admit(pew, Role::Viewer);
    json body{{"format", 99}, {"library", k_library}, {"machine", pew.machine}, {"sequence", 2},
              {"seen", {entry_digest(f.store, pew.machine, 1)}}, {"time", ""}, {"kind", "name"}, {"name", "Pew"}};
    const auto text = seventhslide::sync::seal_entry(std::move(body), {{k_signed_as_computer, &pew.key}});
    CHECK_THROWS_AS(offer(f.store, text), std::runtime_error);
    CHECK(f.members().find(pew.machine)->name == "pew");
}

TEST_CASE("A use of the founding's code, and a removal after it, count on every computer, whichever of two entries of "
          "one number each had",
          "[sync][members]")
{
    // A member who writes two second entries: the church hears of the one, ben of the other.
    const bool church_heard_name = GENERATE(false, true);
    const bool names_nothing = GENERATE(false, true);
    CAPTURE(church_heard_name, names_nothing);
    Founded f;
    auto ben = who("ben");
    auto xan = who("xan");
    f.admit(ben);
    f.admit(xan);
    seventhslide::test::TempDir dir;
    FolderStore at_ben(dir.path / "sync");
    copy_member_entries(f.store, at_ben);
    const auto name = member_entry(f.store, k_library, xan, 2, seen_in(f.store), "name", {{"name", "Xan"}}, {});
    // One that nobody can take is taken by nobody, and so is what rests on it.
    const auto seen = names_nothing ? json{std::string(64, '1')} : seen_in(f.store);
    const auto other = member_entry(f.store, k_library, xan, 2, seen, "name", {{"name", "Xander"}}, {});
    const auto give = [](FolderStore& store, const std::string& text) {
        seventhslide::sync::EntryGate gate(store, k_library, "church");
        try {
            gate.check(seventhslide::sync::entry_name(text).digest, text);
            gate.keep();
        } catch (const seventhslide::sync::NotYet&) {
        }
    };
    give(f.store, church_heard_name ? name : other);
    give(at_ben, church_heard_name ? other : name);

    const auto recovery = *seventhslide::sync::key_from_recovery_code(f.founded.recovery_code);
    const auto admin = f.log.replace_admin("consider the ravens", recovery, k_quick).admin;
    f.log.remove(xan.machine, admin);
    take_entries(f.store, at_ben);
    take_entries(at_ben, f.store);
    const auto there = read_members(at_ben, k_library);
    INFO(describe(there));
    CHECK(at_ben.entries() == f.store.entries());
    CHECK(there.on_list(xan.key.public_key()).empty());
    CHECK(there.admin == admin.public_key());
    CHECK(said(there) == said(f.members()));
    check_everywhere(f.store);
}

TEST_CASE("An entry passed on with a signature left out, or another put in, is damaged, and comes whole from the next",
          "[sync][members]")
{
    Founded f;
    auto xan = who("xan");
    f.admit(xan);
    seventhslide::test::TempDir dir;
    FolderStore there(dir.path / "sync");
    copy_member_entries(f.store, there);
    f.log.set_size_limit(1000, f.admin());
    const auto text = entry_text(f.store, "church", entry_numbers(f.store, "church").back());
    const auto line = text.find('\n');
    auto head = json::parse(text.substr(0, line));
    auto& signatures = head.at("signatures");
    REQUIRE(signatures.size() == 2);
    SECTION("the admin's left out") { signatures.erase(1); }
    SECTION("a stranger's put first")
    {
        const auto stranger = SigningKey::generate();
        auto forged = signatures[1];
        forged["key"] = stranger.public_key().base64();
        forged["signature"] = seventhslide::crypto::to_base64(stranger.sign(text.substr(line + 1)));
        signatures.insert(signatures.begin(), forged);
    }
    SECTION("the two the other way round") { std::swap(signatures[0], signatures[1]); }
    const auto changed = head.dump() + text.substr(line);
    REQUIRE(seventhslide::sync::entry_name(changed) == seventhslide::sync::entry_name(text));
    CHECK_THROWS_AS(offer(there, changed), seventhslide::sync::DamagedFile);
    take_entries(f.store, there);
    CHECK(read_members(there, k_library).size_limit == 1000);
}
