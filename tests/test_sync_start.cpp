// What a sync begins with (sync/sync_start.hpp), and what holds of the
// computers of a library as the member list lets them in, takes away their say
// and gives it back: all those on the list come to hold the same, and only what
// counts.

#include "member_library.hpp"
#include "random_edits.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"

#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_start.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using sync::FileCounts;
using sync::FileId;
using sync::FileLabel;
using sync::RecordId;
using sync::Role;
using sync::SnapshotLabel;
using sync::SnapshotName;
using test::MemberLibrary;
using test::uid;
using Did = MemberLibrary::Did;

namespace {

const RecordId k_hope{"songs", uid('1')};
const RecordId k_joy{"songs", uid('2')};
const RecordId k_grace{"songs", uid('3')};
const RecordId k_peace{"songs", uid('4')};

/// More files than any computer writes.
constexpr std::int64_t k_far_too_many = std::int64_t{1} << 40;

SnapshotLabel snapshot(std::string machine, const FileCounts& counts)
{
    SnapshotLabel out;
    out.machine = std::move(machine);
    for (const auto& [writer, count] : counts) {
        out.files[writer].count = count;
    }
    return out;
}

std::map<FileId, FileLabel> labels(const std::vector<FileLabel>& of)
{
    std::map<FileId, FileLabel> out;
    for (const auto& label : of) {
        out.emplace(label.file, label);
    }
    return out;
}

FileLabel label(const std::string& machine, std::int64_t sequence, std::int64_t last, std::int64_t counter = 1)
{
    return {.origin = {}, .file = {machine, sequence}, .last = last, .counter = counter, .seen = {}, .media = {}};
}

void write(MemberLibrary& computer, const RecordId& song, const std::string& title)
{
    REQUIRE(db::write_record(computer.db, song.table, song.key, {{"title", title}, {"lyrics", ""}}).written);
}

/// The title of ``song`` in ``computer``'s library; empty when it has none.
std::string title(MemberLibrary& computer, const RecordId& song)
{
    const auto row = db::read_record(computer.db, song.table, song.key);
    return row ? row->at("title").get<std::string>() : "";
}

/// Checks that two libraries hold the same files, and the same by them.
void check_same(MemberLibrary& a, MemberLibrary& b)
{
    const auto one = a.whole();
    const auto other = b.whole();
    CHECK(one.absorbed == other.absorbed);
    CHECK(one.records == other.records);
    CHECK(one.values == other.values);
    CHECK(one.deletes == other.deletes);
}

/// A library the church put online, with a song in it, and Ada, an editor.
struct Parish {
    MemberLibrary church{"church", std::string(32, 'e')};
    crypto::SigningKey admin = church.found();
    MemberLibrary ada{"ada", std::string(32, 'e')};

    Parish()
    {
        write(church, k_hope, "Hope");
        REQUIRE(church.sync() == Did::Synced);
        ada.join(church, admin);
        REQUIRE(ada.sync() == Did::Synced);
        REQUIRE(title(ada, k_hope) == "Hope");
    }

    /// The church makes ``computer`` ``role`` by what it holds itself.
    void make(MemberLibrary& computer, Role role)
    {
        church.log().set_role(computer.id(), role, church.held(), admin);
    }
    void remove(MemberLibrary& computer) { church.log().remove(computer.id(), church.held(), admin); }

    /// Ada sends Joy, which the church takes, and Grace, which it does not get
    /// before it makes Ada a viewer.
    void ada_is_made_a_viewer()
    {
        write(ada, k_joy, "Joy");
        REQUIRE(ada.sync() == Did::Synced);
        church.meet(ada);
        REQUIRE(church.sync() == Did::Synced);
        write(ada, k_grace, "Grace");
        REQUIRE(ada.sync() == Did::Synced);
        make(ada, Role::Viewer);
    }
};

}  // namespace

TEST_CASE("Snapshots are joined only for files that are not here, the newest that has them first", "[sync][start]")
{
    const auto newest = snapshot("ada", {{"ada", 9}, {"ben", 4}});
    const auto older = snapshot("ben", {{"ada", 2}, {"ben", 4}, {"eve", 3}});
    const auto oldest = snapshot("eve", {{"ada", 1}, {"eve", 3}});
    const std::vector joinable{oldest, newest, older};

    SECTION("none where the files are here")
    {
        const auto from = sync::sources_of({{"ada", 3}}, {{"ada", 1}}, joinable, {{"ada", {1, 2, 3, 5}}});
        CHECK(from.snapshots.empty());
        CHECK(from.missing.empty());
    }
    SECTION("the files go on from it, and the next is for what it lacks")
    {
        const auto from =
            sync::sources_of({{"ada", 10}, {"eve", 4}}, {}, joinable, {{"ada", {10, 11, 13}}, {"eve", {4}}});
        CHECK(from.snapshots == std::vector<SnapshotName>{{"ada", 13}, {"ben", 9}});
        CHECK(from.missing.empty());
    }
    SECTION("what is in none is missing, and a needed count of 0 is not")
    {
        const auto from = sync::sources_of({{"ada", 4}, {"eve", 5}, {"gil", 0}, {"ivy", 1}}, {{"ada", 4}}, joinable,
                                     {{"eve", {5}}});
        CHECK(from.snapshots == std::vector<SnapshotName>{{"ben", 9}});
        CHECK(from.missing == std::set<std::string>{"eve", "ivy"});
    }
    SECTION("one that says there are more files than anybody has costs nothing")
    {
        const auto last = sync::k_max_sequence - 1;
        const auto from = sync::sources_of({{"ada", last}}, {}, {snapshot("ada", {{"ada", last}})}, {});
        CHECK(from.missing.empty());
    }
}

TEST_CASE("Files are folded in after their writer's earlier ones, and what was sent in one go together",
          "[sync][start]")
{
    using Files = std::vector<FileId>;
    const auto stored = labels({label("ada", 1, 2), label("ada", 2, 2), label("ada", 3, 5), label("ada", 4, 5),
                                label("ben", 2, 2), label("ben", 3, 3), label("eve", 1, 1), label("eve", 3, 3)});
    CHECK(sync::ready_of({}, stored) == Files{{"ada", 1}, {"ada", 2}, {"eve", 1}});
    CHECK(sync::ready_of({{"ada", 2}, {"ben", 1}, {"eve", 3}}, stored) == Files{{"ben", 2}, {"ben", 3}});

    // A snapshot that ended within what was sent in one go: those it holds too.
    auto whole = stored;
    whole.emplace(FileId{"ada", 5}, label("ada", 5, 5));
    CHECK(sync::ready_of({{"ada", 4}, {"ben", 3}, {"eve", 3}}, whole) == Files{{"ada", 3}, {"ada", 4}, {"ada", 5}});
    whole.erase({"ada", 3});
    CHECK(sync::ready_of({{"ada", 4}, {"ben", 3}, {"eve", 3}}, whole) == Files{{"ada", 4}, {"ada", 5}});
}

TEST_CASE("A file whose counter is far ahead waits until the library holds more", "[sync][start]")
{
    using Files = std::vector<FileId>;
    const auto most = sync::most_counter(1);
    const auto at = [&](std::int64_t counter) {
        return labels({label("ada", 1, 1, counter), label("ada", 2, 2, 2), label("ben", 1, 1), label("ben", 2, 2)});
    };
    CHECK(sync::ready_of({}, at(most)).size() == 4);
    CHECK(sync::ready_of({}, at(sync::most_counter(3))) == Files{{"ben", 1}, {"ben", 2}, {"ada", 1}, {"ada", 2}});
    CHECK(sync::ready_of({}, at(sync::most_counter(3) + 1)) == Files{{"ben", 1}, {"ben", 2}});
}

TEST_CASE("An editor that holds files that do not count sends one that makes them count, once", "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    p.ada.meet(ben);
    REQUIRE(p.ada.sync() == Did::Synced);
    REQUIRE(title(p.ada, k_joy) == "Joy");

    // Ben is removed by the church, which had not got that file.
    p.remove(ben);
    p.ada.meet(p.church);
    REQUIRE(sync::owed_by(p.ada.id(), p.ada.held(), p.ada.gate()) == sync::Owed::Vouch);
    const bool works = GENERATE(false, true);
    if (works) {
        write(p.ada, k_grace, "Grace");
    }
    const auto sent = sync::count_of(p.ada.held(), p.ada.id());
    const bool stops = GENERATE(false, true);
    if (stops) {
        p.ada.stops_after_stored = true;
        CHECK_THROWS_AS(p.ada.sync(), test::AppStops);
        p.ada.start();
    }
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == sent + 1);
    CHECK(sync::owed_by(p.ada.id(), p.ada.held(), p.ada.gate()) == sync::Owed::Nothing);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == sent + 1);

    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy) == "Joy");
    check_same(p.church, p.ada);
}

TEST_CASE("An editor sends no file that says nothing unless more files count by it", "[sync][start]")
{
    const auto add = [](sync::Members& list, const std::string& machine, bool removed) -> sync::Member& {
        sync::Member member{.machine = machine, .key = test::named(machine).key.public_key()};
        member.removed = removed;
        member.files_kept = removed ? 0 : sync::k_all_files;
        return list.members.emplace(machine, std::move(member)).first->second;
    };
    sync::Members list;
    add(list, "ada", false);
    auto& ben = add(list, "ben", true);
    // An entry that takes Ben off the list, whose writer says it had all of
    // Ada's files, and ``bens`` of his.
    const auto held_to = [&](std::int64_t bens) {
        list.limits.push_back(std::make_shared<const sync::Members::Limit>(sync::Members::Limit{
            .held = {{"ada", k_far_too_many}, {"ben", bens}}, .about = {"ben"}, .editors = {"ada"}, .counted = {}}));
    };
    const test::TempDir dir;
    sync::FolderStore store(dir.path / "sync");
    sync::Vouches vouches(store);
    FileCounts held{{"ada", 4}, {"ben", 3}};
    const auto owed = [&] { return sync::owed_by("ada", held, sync::Gate(list, &vouches)); };
    const auto counts = [&] { return sync::Gate(list, &vouches).counted("ben"); };
    const auto sends = [&] {
        const auto next = ++held.at("ada");
        auto file = label("ada", next, next);
        file.seen = {{"ben", 3}};
        vouches.add(file);
    };

    SECTION("all of them")
    {
        CHECK(owed() == sync::Owed::Vouch);
        sends();
        CHECK(counts() == 3);
        CHECK(owed() == sync::Owed::Nothing);
    }
    SECTION("some of them, once")
    {
        held_to(2);
        CHECK(owed() == sync::Owed::Vouch);
        sends();
        CHECK(counts() == 2);
        CHECK(owed() == sync::Owed::Nothing);
    }
    SECTION("none of them")
    {
        held_to(0);
        CHECK(owed() == sync::Owed::Nothing);
    }
    SECTION("those of a signage machine, which count on no one's word")
    {
        ben.role = Role::Signage;
        CHECK(owed() == sync::Owed::Nothing);
    }
}

TEST_CASE("What an admin's entry with counts far too high holds back has its editor send no file that says nothing, "
          "and comes to all by a snapshot",
          "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    p.ada.meet(ben);
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.log().remove(ben.id(), {{"church", 1}, {p.ada.id(), k_far_too_many}}, p.admin);
    p.ada.meet(p.church);

    const auto stored = p.ada.stored();
    for (int i = 0; i < 3; ++i) {
        REQUIRE(p.ada.sync() == Did::Synced);
        CHECK(p.ada.stored() == stored);
    }
    CHECK(title(p.ada, k_joy) == "Joy");

    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_grace) == "Grace");
    CHECK(title(p.church, k_joy).empty());

    p.ada.write_snapshot();
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy) == "Joy");
    check_same(p.church, p.ada);
}

TEST_CASE("What only a snapshot of a computer made a viewer held is in one an editor writes at its next sync, "
          "though it counts nowhere",
          "[sync][start]")
{
    Parish p;
    const std::string library(32, 'e');
    MemberLibrary ben("ben", library);
    MemberLibrary carl("carl", library);
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    p.church.meet(ben);
    REQUIRE(p.church.sync() == Did::Synced);
    carl.join(p.church, p.admin);
    REQUIRE(carl.sync() == Did::Synced);
    carl.write_snapshot();
    p.church.meet(carl);
    p.church.let_files_go({&carl});
    REQUIRE_FALSE(p.church.stored().contains("file " + ben.id() + " 1"));

    // By counts far too high, Ben's file counts by that snapshot alone.
    p.church.log().remove(ben.id(), {{p.church.id(), k_far_too_many}, {carl.id(), k_far_too_many}}, p.admin);
    REQUIRE(p.church.gate().counted(ben.id()) == 1);
    p.make(carl, Role::Viewer);
    REQUIRE(p.church.gate().counted(ben.id()) == 0);

    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.gate().counted(ben.id()) == 1);
    MemberLibrary eve("eve", library);
    eve.join(p.church, p.admin);
    REQUIRE(eve.sync() == Did::Synced);
    CHECK(title(eve, k_joy) == "Joy");
    check_same(eve, p.church);
}

TEST_CASE("A snapshot brings files that do not count where it comes, as they do by it", "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    p.ada.meet(ben);
    REQUIRE(p.ada.sync() == Did::Synced);
    p.ada.write_snapshot();
    p.remove(ben);
    p.church.write_snapshot();

    p.ada.take_entries(p.church);
    const auto sent = sync::count_of(p.ada.held(), p.ada.id());
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == sent);
    REQUIRE(p.church.gate().counted(ben.id()) == 0);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy) == "Joy");
    check_same(p.church, p.ada);
}

TEST_CASE("What one editor alone took of a removed computer's comes to all once it syncs, though a snapshot without "
          "it holds the file that vouched for it",
          "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    const auto bens = ben.id();
    p.ada.meet(ben);
    REQUIRE(p.ada.sync() == Did::Synced);
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);

    // The church removes Ben, not having heard of that file, and gets Ada's,
    // made with it, without it.
    p.remove(ben);
    p.church.take_entries(p.ada);
    p.ada.take_entries(p.church);
    REQUIRE(p.church.take_files(p.ada, p.ada.id()));
    REQUIRE(p.church.sync() == Did::Synced);
    REQUIRE(title(p.church, k_grace) == "Grace");
    REQUIRE(sync::count_of(p.church.held(), bens) == 0);
    p.church.write_snapshot();
    REQUIRE(p.ada.take_files(p.church));
    p.church.let_files_go({&p.ada});
    p.church.check_counts();
    p.ada.let_files_go({&p.church});
    p.ada.check_counts();
    MemberLibrary eve("eve", std::string(32, 'e'));
    eve.join(p.church, p.admin);
    REQUIRE(eve.sync() == Did::Synced);
    CHECK(title(eve, k_grace) == "Grace");
    // Whose apps were started again meanwhile.
    const auto started = GENERATE(as<std::string>(), "nobody's", "the church's", "all");
    CAPTURE(started);
    for (auto* computer : {&p.church, &p.ada, &eve}) {
        if (started == "all" || (started == "the church's" && computer == &p.church)) {
            computer->start();
        }
        CHECK(computer->gate().counted(bens) == 0);
    }

    // Ada does nothing.
    p.ada.take_entries(p.church);
    const auto sent = sync::count_of(p.ada.held(), p.ada.id());
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == sent + 1);
    for (auto* computer : {&p.church, &eve}) {
        computer->meet(p.ada);
        REQUIRE(computer->sync() == Did::Synced);
        CHECK(computer->gate().counted(bens) == 1);
        CHECK(title(*computer, k_joy) == "Joy");
        check_same(*computer, p.ada);
    }
}

TEST_CASE("A computer made a viewer builds its library anew without what it sent past what counts", "[sync][start]")
{
    Parish p;
    p.ada_is_made_a_viewer();
    write(p.ada, k_peace, "Peace");
    p.ada.meet(p.church);
    REQUIRE(sync::owed_by(p.ada.id(), p.ada.held(), p.ada.gate()) == sync::Owed::Rebuild);
    CHECK(p.ada.sync() == Did::Rebuilt);
    CHECK(title(p.ada, k_joy) == "Joy");
    CHECK(title(p.ada, k_grace).empty());
    CHECK(title(p.ada, k_peace).empty());
    check_same(p.ada, p.church);
    CHECK(p.ada.sync() == Did::Synced);
    check_same(p.ada, p.church);
}

TEST_CASE("A computer that holds nothing that counts builds its library anew from what the others have",
          "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_joy, "Joy");
    REQUIRE(ben.sync() == Did::Synced);
    // All that Vi has got yet is that file, and the church takes Ben off the
    // list without it.
    MemberLibrary vi("vi", std::string(32, 'e'));
    vi.join_list(p.church, p.admin, Role::Viewer);
    vi.keep(ben.file({ben.id(), 1}));
    REQUIRE(vi.sync() == Did::Synced);
    REQUIRE(vi.held() == FileCounts{{ben.id(), 1}});
    p.remove(ben);
    vi.take_entries(p.church);
    CHECK(vi.sync() == Did::Waits);

    if (GENERATE(false, true)) {
        p.church.write_snapshot();
        p.church.let_files_go({});
    }
    vi.meet(p.church);
    CHECK(vi.sync() == Did::Rebuilt);
    CHECK(title(vi, k_joy).empty());
    check_same(vi, p.church);
}

TEST_CASE("A library that is to be built anew is as it was while files it needs are nowhere", "[sync][start]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    p.ada_is_made_a_viewer();
    // The church's file is in no store, and in a snapshot of Ben's alone, whom
    // the church makes a viewer.
    ben.write_snapshot();
    p.church.meet(ben);
    p.church.let_files_go({});
    p.ada.meet(ben);
    p.ada.let_files_go({});
    p.make(ben, Role::Viewer);
    p.ada.meet(p.church);

    REQUIRE(p.ada.sync() == Did::Waits);
    const auto changes = p.ada.changes_made();
    CHECK(p.ada.sync() == Did::Waits);
    CHECK(p.ada.changes_made() == changes);
    CHECK(title(p.ada, k_grace) == "Grace");

    SECTION("an editor that holds them writes a snapshot at its next sync")
    {
        REQUIRE(p.church.sync() == Did::Synced);
        p.ada.meet(p.church);
        CHECK(p.ada.sync() == Did::Rebuilt);
        CHECK(title(p.ada, k_grace).empty());
        check_same(p.ada, p.church);
    }
    SECTION("it is made an editor again, and keeps all it holds")
    {
        const auto before = p.ada.id();
        p.make(p.ada, Role::Editor);
        p.ada.meet(p.church);
        CHECK(p.ada.sync() == Did::Synced);
        CHECK(p.ada.id() != before);
        CHECK(title(p.ada, k_grace) == "Grace");
        p.church.meet(p.ada);
        CHECK(p.church.sync() == Did::Synced);
        CHECK(title(p.church, k_grace) == "Grace");
        check_same(p.ada, p.church);
    }
}

TEST_CASE("A computer that is to build its library anew takes back files it let go of", "[sync][start]")
{
    Parish p;
    MemberLibrary vi("vi", std::string(32, 'e'));
    vi.join(p.church, p.admin, Role::Viewer);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.ada.write_snapshot();
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    vi.meet(p.church);
    REQUIRE(vi.sync() == Did::Synced);
    vi.let_files_go({});
    // Vi alone gets one more of Ada's, whose snapshot may be joined no more.
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    vi.meet(p.ada);
    REQUIRE(vi.sync() == Did::Synced);
    p.make(p.ada, Role::Viewer);
    vi.take_entries(p.church);
    REQUIRE(vi.sync() == Did::Waits);

    vi.meet(p.church);
    CHECK(vi.sync() == Did::Rebuilt);
    CHECK(title(vi, k_joy) == "Joy");
    CHECK(title(vi, k_grace).empty());
    check_same(vi, p.church);
}

TEST_CASE("A computer made an editor again goes on under another machine id", "[sync][start]")
{
    Parish p;
    p.ada_is_made_a_viewer();
    const auto before = p.ada.id();
    const bool knew = GENERATE(false, true);
    if (knew) {
        p.ada.meet(p.church);
        REQUIRE(p.ada.sync() == Did::Rebuilt);
    }
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    write(p.ada, k_peace, "Peace");
    const int stops = GENERATE(0, 1, 2);
    if (stops > 0) {
        (stops == 1 ? p.ada.stops_before_move : p.ada.stops_after_move) = true;
        CHECK_THROWS_AS(p.ada.sync(), test::AppStops);
        p.ada.start();
    }
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto after = p.ada.id();
    CHECK(p.ada.ids() == std::vector{before, after});
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.id() == after);

    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy) == "Joy");
    CHECK(title(p.church, k_peace) == "Peace");
    // What it had dropped as a viewer stays out.
    CHECK(title(p.church, k_grace) == (knew ? "" : "Grace"));
    CHECK(p.church.gate().counted(before) == (knew ? 1 : 2));
    CHECK(sync::count_of(p.church.held(), after) == 1);
    check_same(p.church, p.ada);
}

TEST_CASE("A computer that moves takes along what it sent and had not folded in, but what it sent before it learned "
          "that it was a viewer",
          "[sync][start]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    write(p.ada, k_grace, "Grace");
    p.ada.stops_after_stored = true;
    CHECK_THROWS_AS(p.ada.sync(), test::AppStops);
    p.ada.start();
    const auto before = p.ada.id();

    p.make(p.ada, Role::Viewer);
    const bool knew = GENERATE(false, true);
    if (knew) {
        p.ada.meet(p.church);
        REQUIRE(p.ada.sync() == Did::Synced);
        CHECK(title(p.ada, k_grace).empty());
    }
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(title(p.ada, k_grace) == (knew ? "" : "Grace"));
    CHECK(p.ada.gate().counted(before) == (knew ? 1 : 2));
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    check_same(p.church, p.ada);
}

TEST_CASE("A computer put back from before its move goes by the move it finds", "[sync][start]")
{
    Parish p;
    MemberLibrary put_back("ada", std::string(32, 'e'));
    put_back.meet(p.church);
    REQUIRE(put_back.sync() == Did::Synced);

    p.make(p.ada, Role::Viewer);
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);

    REQUIRE(put_back.id() != p.ada.id());
    put_back.meet(p.church);
    CHECK(put_back.ids() == p.ada.ids());
    REQUIRE(put_back.sync() == Did::Synced);
    check_same(put_back, p.church);
}

TEST_CASE("A computer put back from before its move waits while the move does", "[sync][start]")
{
    Parish p;
    MemberLibrary eve("eve", std::string(32, 'e'));
    eve.join(p.church, p.admin);
    MemberLibrary put_back("ada", std::string(32, 'e'));
    put_back.meet(p.church);
    REQUIRE(put_back.sync() == Did::Synced);

    p.make(p.ada, Role::Viewer);
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    // Ada moves having seen what Eve says since.
    eve.log().rename("Eve's laptop");
    p.ada.meet(eve);
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);

    const auto before = put_back.id();
    put_back.take_entries(p.church, FileId{eve.id(), 2});
    const auto stored = put_back.stored();
    for (int i = 0; i < 2; ++i) {
        CHECK(put_back.sync() == Did::Waits);
        CHECK(put_back.id() == before);
        CHECK(put_back.stored() == stored);
    }
    put_back.meet(p.church);
    CHECK(put_back.ids() == p.ada.ids());
    REQUIRE(put_back.sync() == Did::Synced);
    check_same(put_back, p.church);
}

TEST_CASE("A copy of a library that moves, not having heard that its computer left, is off the list, and stays as its "
          "user left it",
          "[sync][start]")
{
    Parish p;
    MemberLibrary put_back("ada", std::string(32, 'e'));
    p.make(p.ada, Role::Viewer);
    p.make(p.ada, Role::Editor);
    put_back.meet(p.church);
    REQUIRE(put_back.sync() == Did::Synced);
    const auto moved = put_back.id();
    write(put_back, k_joy, "Joy");
    REQUIRE(put_back.sync() == Did::Synced);
    p.ada.log().leave(1);
    p.church.meet(p.ada);

    // The church hears of the move and the leave in either order.
    if (GENERATE(false, true)) {
        put_back.meet(p.ada);
    }
    p.church.meet(put_back);
    put_back.meet(p.church);
    CHECK_FALSE(put_back.on_list());
    CHECK(put_back.id() == moved);
    const auto changes = put_back.changes_made();
    CHECK(put_back.sync() == Did::Stopped);
    CHECK(put_back.changes_made() == changes);
    CHECK(title(put_back, k_joy) == "Joy");
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.gate().counted(moved) == 0);
    CHECK(title(p.church, k_hope) == "Hope");
    CHECK(title(p.church, k_joy).empty());
}

TEST_CASE("A computer whose user joined again goes on as it joined, on every computer, though it had moved by itself "
          "and nobody had heard",
          "[sync][start]")
{
    Parish p;
    p.make(p.ada, Role::Viewer);
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto moved = p.ada.id();

    // Its library was deleted there, and it joins anew with the key it had.
    MemberLibrary again("ada-again", std::string(32, 'e'));
    again.join(p.church, p.admin);
    REQUIRE(again.sync() == Did::Synced);
    write(again, k_grace, "Grace");
    REQUIRE(again.sync() == Did::Synced);
    const auto joined = again.id();
    REQUIRE(joined != moved);

    // What it wrote before comes to the church first, or last.
    if (GENERATE(false, true)) {
        p.church.meet(p.ada);
        p.church.meet(again);
    } else {
        p.church.meet(again);
        p.church.meet(p.ada);
    }
    for (auto* other : {&again, &p.ada}) {
        other->meet(p.church);
    }
    REQUIRE(p.church.sync() == Did::Synced);
    REQUIRE(again.sync() == Did::Synced);
    CHECK(again.id() == joined);
    CHECK(again.on_list());
    CHECK(again.list().find(moved)->removed);
    CHECK(title(p.church, k_grace) == "Grace");
    CHECK(title(p.church, k_joy).empty());
    check_same(p.church, again);
    CHECK(p.ada.sync() == Did::Stopped);
    CHECK(title(p.ada, k_joy) == "Joy");
}

TEST_CASE("The files a computer sent in one go are folded in together, though a snapshot ends among them",
          "[sync][start]")
{
    Parish p;
    for (const auto& song : {k_joy, k_grace, k_peace}) {
        write(p.ada, song, "A song");
    }
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    MemberLibrary vi("vi", std::string(32, 'e'));
    vi.join(p.church, p.admin);
    REQUIRE(vi.sync() == Did::Synced);
    MemberLibrary mallory("mallory", std::string(32, 'e'));
    mallory.join(p.church, p.admin);
    REQUIRE(mallory.sync() == Did::Synced);

    // Ada deletes the three in as many files, and goes on.
    const auto first = sync::count_of(p.ada.held(), p.ada.id()) + 1;
    p.ada.file_bytes = 1;
    p.ada.start();
    for (const auto& song : {k_joy, k_grace, k_peace}) {
        REQUIRE(db::delete_record(p.ada.db, song.table, song.key));
    }
    REQUIRE(p.ada.sync() == Did::Synced);
    write(p.ada, k_hope, "Hope springs");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto ada = p.ada.id();
    REQUIRE(sync::count_of(p.ada.held(), ada) == first + 3);

    // Altered software takes two of the three, and writes a snapshot.
    sync::Arrived two;
    for (const auto sequence : {first, first + 1}) {
        const auto file = p.ada.file({ada, sequence});
        two.files.push_back(file->read.changes.value());
        two.stamps.emplace(FileId{ada, sequence}, file->read.stamp);
    }
    mallory.state->take(std::move(two), p.ada.state->state().greatest_counter);
    const auto cut = mallory.write_snapshot();
    REQUIRE(cut->label.files.at(ada).count == first + 1);

    const bool rebuilds = GENERATE(false, true);
    CAPTURE(rebuilds);
    if (rebuilds) {
        // Vi has them all by a snapshot that may be joined no more, and work of
        // its own that does not count.
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        MemberLibrary carl("carl", std::string(32, 'e'));
        carl.join(p.church, p.admin);
        REQUIRE(carl.sync() == Did::Synced);
        vi.take_entries(p.church);
        vi.keep(carl.write_snapshot());
        write(vi, k_joy, "Joy");
        REQUIRE(vi.sync() == Did::Synced);
        REQUIRE(sync::count_of(vi.held(), ada) == first + 3);
        p.make(carl, Role::Viewer);
        p.make(vi, Role::Viewer);
        vi.take_entries(p.church);
        vi.keep(cut);
    } else {
        vi.take_entries(p.church);
        vi.keep(cut);
        REQUIRE(vi.sync() == Did::Synced);
        REQUIRE(sync::count_of(vi.held(), ada) == first + 1);
    }
    vi.keep(p.ada.file({ada, first + 2}));
    vi.keep(p.ada.file({ada, first + 3}));
    const auto held = vi.held();
    for (int i = 0; i < 2; ++i) {
        CHECK(vi.sync() == (rebuilds ? Did::Waits : Did::Synced));
        CHECK(vi.held() == held);
    }

    // Nor does one that has them all let go of a part of them.
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    p.church.keep(cut);
    p.church.let_files_go({&p.ada});
    CHECK(p.church.stored().contains("file " + ada + " " + std::to_string(first)));
    CHECK_FALSE(p.church.stored().contains("file " + ada + " " + std::to_string(first - 1)));

    vi.keep(p.ada.write_snapshot());
    CHECK(vi.sync() == (rebuilds ? Did::Rebuilt : Did::Synced));
    CHECK(title(vi, k_joy).empty());
    CHECK(title(vi, k_hope) == "Hope springs");
    check_same(vi, p.ada);
}

TEST_CASE("The library of a computer off the list stays as its user left it", "[sync][start]")
{
    Parish p;
    const bool viewer = GENERATE(false, true);
    if (viewer) {
        p.ada_is_made_a_viewer();
    } else {
        write(p.ada, k_grace, "Grace");
        REQUIRE(p.ada.sync() == Did::Synced);
    }
    p.remove(p.ada);
    p.ada.meet(p.church);
    write(p.ada, k_peace, "Peace");
    const auto changes = p.ada.changes_made();
    const auto stored = p.ada.stored();
    CHECK(p.ada.sync() == Did::Stopped);
    CHECK(p.ada.changes_made() == changes);
    CHECK(p.ada.stored() == stored);
    CHECK(title(p.ada, k_grace) == "Grace");
    CHECK(title(p.ada, k_peace) == "Peace");

    // One the list has never heard of is not on it.
    CHECK(sync::owed_by("nobody", {}, p.ada.gate()) == sync::Owed::Stop);
}

TEST_CASE("Whatever is done to the list, those on it come to hold the same, only what counts, and all that editors "
          "held",
          "[sync][start]")
{
    const std::string library(32, 'e');
    const int first = test::env_number("SEVENTHSLIDE_SEED", 0);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 12);
    std::map<sync::Owed, int> owed;
    int waited = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        test::Dice dice(static_cast<unsigned>(seed));
        test::RandomEdits work(static_cast<unsigned>(seed));
        const test::TempDir media;
        std::vector<std::unique_ptr<MemberLibrary>> all;
        all.push_back(std::make_unique<MemberLibrary>("church", library));
        auto& church = *all.front();
        const auto admin = church.found();
        work.fill(church.db);
        REQUIRE(church.sync() == Did::Synced);
        std::vector<std::string> names{"ada", "ben", "eve", "ada-2", "ivy", "ben-2", "ada-3"};
        std::ranges::reverse(names);

        const auto edits_now = [](MemberLibrary& computer) {
            return computer.on_list() && computer.list().may_write(computer.id());
        };
        const auto syncs = [&](MemberLibrary& computer) {
            const auto changes = computer.changes_made();
            const auto stored = computer.stored();
            const auto did = computer.sync();
            if (did == Did::Stopped) {
                CHECK(computer.changes_made() == changes);
                CHECK(computer.stored() == stored);
            }
            waited += did == Did::Waits ? 1 : 0;
            return did;
        };
        const auto lets_go = [](MemberLibrary& computer, const std::vector<MemberLibrary*>& others) {
            computer.let_files_go(others);
            computer.check_counts();
        };
        for (int step = 0; step < 90; ++step) {
            auto& one = *dice.of(all);
            auto& other = *dice.of(all);
            const auto what = dice.below(20);
            if (what < 6) {
                if (!one.held().empty()) {
                    work.edit(one.db, media.path);
                }
            } else if (what < 11) {
                if (dice.one_in(20)) {
                    one.start();
                }
                if (dice.one_in(10)) {
                    const std::vector stops{&one.stops_after_stored, &one.stops_before_move, &one.stops_after_move};
                    *dice.of(stops) = true;
                }
                try {
                    const auto did = syncs(one);
                    if (did == Did::Synced && edits_now(one) && !one.held().empty() && dice.one_in(6)) {
                        one.write_snapshot();
                    }
                    if (did == Did::Synced && dice.one_in(4)) {
                        lets_go(one, {&church});
                    }
                } catch (const test::AppStops&) {
                    one.start();
                }
            } else if (what < 15) {
                if (&one != &other && one.on_list() && other.on_list()) {
                    one.meet(other);
                }
            } else if (what < 17) {
                if (!names.empty() && edits_now(one) && !one.held().empty()) {
                    all.push_back(std::make_unique<MemberLibrary>(names.back(), library));
                    names.pop_back();
                    all.back()->join(one, admin, dice.one_in(3) ? Role::Viewer : Role::Editor);
                }
            } else {
                const auto now = one.list();
                std::vector<const sync::Member*> others;
                for (const auto& [machine, member] : now.members) {
                    if (!member.removed && machine != "church" && machine != one.id()) {
                        others.push_back(&member);
                    }
                }
                if (others.empty() || !edits_now(one) || one.held().empty()) {
                    continue;
                }
                const auto& about = *dice.of(others);
                if (what == 19 && dice.one_in(4)) {
                    one.log().remove(about.machine, one.held(), admin);
                } else {
                    one.log().set_role(about.machine, sync::edits(about.role) ? Role::Viewer : Role::Editor,
                                       one.held(), admin);
                }
            }
        }

        // All that are on the list hear all of it. One that was told of a
        // removal that does not count has more to say once it is met.
        const auto on_list = [&](MemberLibrary& computer) {
            const auto now = church.list();
            const auto* member = now.find(computer.id());
            return member != nullptr && !member->removed;
        };
        for (std::size_t told = 0; told < all.size(); ++told) {
            for (const auto& computer : all) {
                if (computer->on_list() || on_list(*computer)) {
                    church.take_entries(*computer);
                }
            }
        }
        std::vector<MemberLibrary*> met;
        for (const auto& computer : all) {
            computer->stops_after_stored = computer->stops_before_move = computer->stops_after_move = false;
            if (on_list(*computer)) {
                computer->take_entries(church);
                met.push_back(computer.get());
            }
        }
        FileCounts kept;
        for (auto* computer : met) {
            if (edits_now(*computer)) {
                for (const auto& [machine, count] : computer->held()) {
                    kept[machine] = std::max(kept[machine], count);
                }
            }
        }
        // They meet until nothing is left to say.
        const auto as_it_is = [&] {
            std::vector<std::pair<std::set<std::string>, int>> out;
            for (auto* computer : met) {
                out.emplace_back(computer->stored(), computer->changes_made());
            }
            return out;
        };
        bool quiet = false;
        for (int round = 0; round < 20 && !quiet; ++round) {
            const auto before = as_it_is();
            for (auto* computer : met) {
                church.meet(*computer);
                static_cast<void>(syncs(*computer));
                church.meet(*computer);
                auto others = met;
                std::erase(others, computer);
                lets_go(*computer, others);
            }
            quiet = as_it_is() == before;
        }
        CHECK(quiet);
        for (auto* computer : met) {
            CAPTURE(computer->id());
            CHECK(computer->sync() == Did::Synced);
            CHECK(counting(computer->held(), computer->gate()) == computer->held());
            for (const auto& [machine, count] : kept) {
                CAPTURE(machine);
                CHECK(sync::count_of(computer->held(), machine) >= count);
            }
            check_same(*computer, church);
        }
        for (const auto& computer : all) {
            for (const auto& [what, times] : computer->owed_so_far) {
                owed[what] += times;
            }
        }
    }
    if (first == 0 && seeds >= 12) {
        // Each is met in these histories.
        CHECK(waited > 0);
        for (const auto what : {sync::Owed::Stop, sync::Owed::Move, sync::Owed::Vouch, sync::Owed::Rebuild}) {
            CAPTURE(static_cast<int>(what));
            CHECK(owed[what] > 0);
        }
    }
}
