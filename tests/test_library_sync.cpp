// One synced library on its own thread (library_sync.hpp): an edit made in
// the window sent a moment after it settles, a pause, and changes from
// another computer reported by table.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/link/sync_turns.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/sync/sync_pass.hpp>

#include "link_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QElapsedTimer>
#include <QScopeGuard>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <map>
#include <vector>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

using Catch::Matchers::ContainsSubstring;
using seventhslide::link::LibrarySync;
using namespace seventhslide::test::link_fixture;
using seventhslide::sync::count_of;
using seventhslide::test::Fault;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultStore;
using seventhslide::test::moved_machine_of;
using seventhslide::test::scaled;
using seventhslide::test::StoreOp;
using seventhslide::test::StoreRole;
using seventhslide::test::wait_until;
using End = Outcome::End;

namespace {

/// What a computer connected said: all is here if ``settled``.
seventhslide::link::HeardOf heard(bool settled)
{
    seventhslide::link::HeardOf out;
    out.connected = true;
    out.heard.settled = settled;
    return out;
}

LibrarySync::Options quick()
{
    LibrarySync::Options o;
    o.box_params = k_quick;
    o.watch_edits = true;
    o.edit_settle_ms = 200;
    o.edit_check_ms = 100;
    return o;
}

/// A library in a folder, its member list founded, with the window's own
/// connection to it and its store's folder. No sync of it is made yet.
struct FoundedLibrary {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    std::filesystem::path root{dir.path / "library"};
    Identity me{named("church", "Church PC")};
    Database window{filled(root)};
    std::string uid{seventhslide::db::library_uid(window)};
    FolderStore store{seventhslide::library::sync_root(root)};
    MemberLog::Founded founded{MemberLog(store, me, uid).found(k_passphrase, k_quick)};

    /// An editor's invite to it.
    std::string invite() { return MemberLog(store, me, uid).invite(Role::Editor, k_expires, founded.admin); }
    /// ``who`` is on its list, as an editor.
    void add_member(const Identity& who)
    {
        MemberLog(store, who, uid).join(seventhslide::sync::read_invite(invite()));
    }
    /// The change files of its own in the store.
    std::vector<std::int64_t> sent() { return store.sequences(Numbered::Changes, "church"); }

private:
    static Database filled(const std::filesystem::path& folder)
    {
        std::filesystem::create_directories(folder);
        auto db = Database::open_file(seventhslide::library::database_file(folder));
        seventhslide::db::ensure_schema(db);
        seventhslide::test::fill_library(db);
        return db;
    }
};

/// A library put online: ``FoundedLibrary``, synced, everything in it shared.
struct Online : FoundedLibrary {
    std::unique_ptr<LibrarySync> sync{std::make_unique<LibrarySync>(root, uid, me, nullptr, quick())};
};

/// ``FoundedLibrary`` with a laptop on its list that has said nothing yet, so
/// that no change file may go; the sync lets go of what may after every sync,
/// and its stores fail as ``faults`` says.
struct HeldBack : FoundedLibrary {
    Identity laptop{named("laptop", "Laptop")};
    std::shared_ptr<FaultPlan> faults{std::make_shared<FaultPlan>()};
    std::unique_ptr<LibrarySync> sync;

    HeldBack() { add_member(laptop); }
    HeldBack(const HeldBack&) = delete;
    HeldBack& operator=(const HeldBack&) = delete;
    /// A held call let go before the sync goes, which waits for its thread.
    ~HeldBack() { faults->clear(); }
    void make_sync()
    {
        auto options = quick();
        options.now_and_then_ms = 0;
        options.snapshot_after = 2;
        options.store = seventhslide::test::faulty(faults);
        sync = std::make_unique<LibrarySync>(root, uid, me, nullptr, options);
    }
    /// Its first change file is sent.
    void share()
    {
        REQUIRE(wait_until([&] { return sent().size() == 1 && !sync->busy(); }));
    }
    /// A second is, and a snapshot holds both.
    void edit_and_snapshot()
    {
        window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
        REQUIRE(wait_until([&] { return sent().size() == 2 && !sync->busy(); }));
        REQUIRE(store.snapshots().size() == 1);
    }
};

/// Once ``sync``'s thread has done what was asked of it before this.
void wait_for_library_thread(LibrarySync& sync)
{
    auto done = std::make_shared<std::atomic<bool>>(false);
    sync.read_auto_send([done](const std::set<std::string>&) { done->store(true); });
    REQUIRE(wait_until([&] { return done->load(); }));
}

/// What ``sql`` counts in the library at ``root``, read through a connection
/// of its own.
int count_in(const std::filesystem::path& root, const std::string& sql)
{
    auto db = Database::open_file(seventhslide::library::database_file(root));
    return db.query_int(sql, -1);
}

/// What a signage machine the church's library does not have said it has.
seventhslide::model::SignageMachine foyer_screen()
{
    seventhslide::model::SignageMachine m;
    m.machine_id = "foyer";
    m.name = "Foyer screen";
    m.reported_at = "2026-12-01T09:00:00Z";
    return m;
}

/// ``table``'s first page in a library's database written over on the disk, as
/// a failing disk leaves one, until ``mend``: whatever reads the table fails,
/// and the rest of the database works. Nothing may write the table meanwhile.
class DamagedTable {
public:
    DamagedTable(Database& window, const std::string& table)
        : window_(window), size_(window.query_int64("PRAGMA page_size", 0)),
          at_((window.query_int64("SELECT rootpage FROM sqlite_schema WHERE name = '" + table + "'", 0) - 1) * size_)
    {
        REQUIRE(at_ > 0);
        // All of it in the file itself, none in the write-ahead log.
        REQUIRE(wait_until([&] { return window_.query_int("PRAGMA wal_checkpoint(TRUNCATE)", 1) == 0; }));
        std::ifstream in(window_.path(), std::ios::binary);
        in.seekg(at_);
        whole_.resize(static_cast<std::size_t>(size_));
        REQUIRE(in.read(whole_.data(), size_).good());
        write(std::string(whole_.size(), 'x'));
    }
    void mend() { write(whole_); }

private:
    void write(const std::string& page)
    {
        {
            std::fstream out(window_.path(), std::ios::binary | std::ios::in | std::ios::out);
            out.seekp(at_);
            REQUIRE(out.write(page.data(), size_).flush().good());
        }
        // A commit, for the other connections to read the file again.
        window_.exec("INSERT INTO sync_state (key, value) VALUES ('test', '1') "
                     "ON CONFLICT (key) DO UPDATE SET value = value + 1");
    }

    Database& window_;
    std::int64_t size_;
    std::int64_t at_;
    std::string whole_;
};

const std::string k_damaged = "The library's database file is damaged.";

/// Why ``sync`` would not send the foyer screen a Stop; empty when it did.
std::string send_stop(LibrarySync& sync)
{
    const auto problem = std::make_shared<std::optional<std::string>>();
    sync.write_send({"foyer", {}, nullptr, {}, 0}, [problem](std::string why) { *problem = std::move(why); });
    REQUIRE(wait_until([&] { return problem->has_value(); }));
    return **problem;
}

/// Each of ``kind``'s files ``from`` has that ``to`` lacks, of every computer
/// but ``except``'s, put in by no gate.
void copy_files(seventhslide::sync::SyncStore& from, seventhslide::sync::SyncStore& to, Numbered kind,
                const std::string& except = {})
{
    for (const auto& machine : from.machines(kind)) {
        if (machine == except) {
            continue;
        }
        const auto have = to.sequences(kind, machine);
        for (const auto n : from.sequences(kind, machine)) {
            if (std::ranges::find(have, n) == have.end()) {
                to.write(kind, machine, n, from.read(kind, machine, n));
            }
        }
    }
}

/// The snapshots ``from`` has are put in ``to``.
void copy_snapshots(seventhslide::sync::SyncStore& from, seventhslide::sync::SyncStore& to)
{
    for (const auto& part : from.parts()) {
        to.write_part(part.sha256, from.read_part(part.sha256));
    }
    for (const auto& name : from.snapshots()) {
        to.write_snapshot(name, from.read_snapshot(name));
    }
}

/// ``church``'s member list entries and admin keys, put in ``to``: what the link
/// brings a computer joining first.
void bring_list(Computer& church, seventhslide::sync::SyncStore& to)
{
    copy_member_entries(church.store, to);
    for (const auto& fp : church.store.admin_keys()) {
        to.write_admin_key(fp, church.store.read_admin_key(fp));
    }
}

}  // namespace

TEST_CASE("A library put online sends everything, then each edit made in the window", "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    CHECK(o.sync->report().arrived);
    CHECK_FALSE(o.sync->report().unsent);

    // An edit in the window, on its own connection: sent once it settles.
    o.window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    // Its file is in the store before that sync is over: an edit made before
    // the sync looks at what is unsent would be found by it.
    REQUIRE(wait_until([&] { return o.sent().size() == 2 && !o.sync->busy(); }));
    CHECK(o.sync->report().changes_sent >= 2);

    // Paused: the edit waits, and goes when the pause ends.
    o.sync->set_paused(true);
    o.window.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
    run_events_for(2500);
    CHECK(o.sent().size() == 2);
    CHECK(o.sync->report().unsent == false);  // not looked at while paused
    o.sync->set_paused(false);
    REQUIRE(wait_until([&] { return o.sent().size() == 3; }));
}

TEST_CASE("A library's size, which a computer joining is told, is its newest snapshot's parts and the media "
          "that fit",
          "[librarysync]")
{
    FoundedLibrary o;
    const auto pictures = seventhslide::library::media_root(o.root) / "images";
    std::filesystem::create_directories(pictures);
    seventhslide::test::write_file_bytes(pictures / "ab12.png", std::string(1234, 'l'));
    auto options = quick();
    options.snapshot_after = 1;
    LibrarySync sync(o.root, o.uid, o.me, nullptr, options);
    REQUIRE(wait_until([&] { return sync.report().snapshots_written > 0 && !sync.busy(); }));

    const auto report = sync.report();
    std::int64_t parts = 0;
    for (const auto& part : sync.store().parts()) {
        parts += part.size;
    }
    CHECK(parts > 0);
    CHECK(report.media.used >= 1234);
    CHECK(report.size == parts + report.media.used);
    CHECK(sync.size() == report.size);
}

TEST_CASE("What a library cannot do is said in words for people", "[librarysync]")
{
    Online c;
    const auto outcome = [](const auto& start) {
        std::optional<nlohmann::json> got;
        start([&](nlohmann::json reply) { got = std::move(reply); });
        REQUIRE(wait_until([&] { return got.has_value(); }));
        CHECK_FALSE(got->value("ok", true));
        return got->value("error", std::string());
    };
    SECTION("work a database refuses")
    {
        CHECK(outcome([&](auto done) {
                  c.sync->run(
                      [](seventhslide::sync::SyncStore&, const Identity&) {
                          Database::open_memory().exec("not a statement");
                          return nlohmann::json{{"ok", true}};
                      },
                      done);
              })
              == "The library could not do that.");
    }
    SECTION("admin work on a request that cannot be read")
    {
        CHECK(outcome([&](auto done) {
                  c.sync->admin({{"action", "invite"}, {"role", "editor"}, {"password", k_passphrase}, {"name", 7}},
                                done);
              })
              == "Some data could not be read: it is not in the form SeventhSlide expects.");
    }
    SECTION("admin work refused")
    {
        const LoggedWarnings logged;
        CHECK(outcome([&](auto done) {
                  c.sync->admin({{"action", "invite"}, {"role", "editor"}, {"password", "not it"}}, done);
              })
              == "That is not the library's admin password.");
        CHECK(logged.count({"not done"}) == 0);  // mistyped, nothing is wrong
    }
    SECTION("a database that cannot be opened")
    {
        const auto root = c.dir.path / "damaged";
        std::filesystem::create_directories(root);
        std::ofstream(seventhslide::library::database_file(root)) << std::string(4096, 'x');
        LibrarySync damaged(root, c.uid, c.me, nullptr, quick());
        REQUIRE(wait_until([&] { return !damaged.report().problem.empty(); }));
        CHECK(damaged.report().problem
              == "The library's database could not be opened. The library's database file is damaged.");
    }
}

TEST_CASE("While a record is too large to sync nothing goes, and all does once it is smaller", "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    // Some 13 MB of lyrics: past the largest record.
    o.window.exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', "
                  "'[V1]\n' || substr(hex(randomblob(6600000)), 1, 13000000))");
    REQUIRE(wait_until([&] { return o.sync->report().end == End::TooLarge && !o.sync->busy(); }));
    REQUIRE(o.sync->report().too_large.has_value());
    CHECK(o.sync->report().too_large->title == "Psalm 119");
    CHECK_FALSE(o.sync->report().problem.empty());
    CHECK(o.sync->report().unsent);
    o.window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    o.sync->sync_now();
    REQUIRE(wait_until([&] { return !o.sync->busy(); }));
    CHECK(o.sent().size() == 1);

    o.window.exec("UPDATE songs SET lyrics = '[V1]\nGreat peace' WHERE title = 'Psalm 119'");
    REQUIRE(wait_until([&] { return o.sent().size() == 2 && !o.sync->busy(); }));
    CHECK_FALSE(o.sync->report().too_large.has_value());
    CHECK(o.sync->report().problem.empty());
    CHECK_FALSE(o.sync->report().unsent);
}

TEST_CASE("A library's sync clears the temp files a crash left in its store", "[librarysync]")
{
    Online church;
    church.sync.reset();
    const auto place = seventhslide::library::sync_root(church.root) / "log" / "church";
    std::filesystem::create_directories(place);
    const auto old_temp = place / "7.json.999999999-0.tmp";
    const auto new_temp = place / "8.json.999999999-1.tmp";
    std::ofstream(old_temp) << "x";
    std::ofstream(new_temp) << "x";
    std::filesystem::last_write_time(old_temp, std::filesystem::file_time_type::clock::now()
                                                   - std::chrono::hours(2));

    church.sync = std::make_unique<LibrarySync>(church.root, church.uid, church.me, nullptr, quick());
    REQUIRE(wait_until([&] { return church.sync->report().opened; }));
    CHECK_FALSE(std::filesystem::exists(old_temp));
    // One written moments ago may be a write still going on.
    CHECK(std::filesystem::exists(new_temp));
}

TEST_CASE("A store's folder that cannot be looked through for what a crash left is logged", "[librarysync]")
{
    FoundedLibrary o;
    const auto parts = seventhslide::library::sync_root(o.root) / "snapshot_parts";
    std::filesystem::create_directories(parts);
    const auto name = std::string(64, 'a');
    std::ofstream(parts / (name + ".json.going")) << "{}";
    const LoggedWarnings logged;
    seventhslide::test::UnlistableFolder folder(parts);
    if (!folder.unlistable()) {
        SKIP("Permissions do not stop this user");
    }
    o.store.remove_old_temps();
    CHECK(logged.count({"What a crash left was not all looked for", "snapshot_parts"}) == 1);
    folder.restore();
    o.store.remove_old_temps();
    CHECK(o.store.keep_part(name));
    CHECK(logged.count({"What a crash left"}) == 1);
}

TEST_CASE("A library with a damaged table says so as it is opened, and syncs once it is mended", "[librarysync]")
{
    FoundedLibrary o;
    DamagedTable outbox(o.window, "sync_outbox");
    auto options = quick();
    options.watch_edits = false;
    LibrarySync sync(o.root, o.uid, o.me, nullptr, options);
    // Before any sync, which would say it too.
    sync.set_paused(true);
    REQUIRE(wait_until([&] { return !sync.report().problem.empty(); }));
    CHECK(sync.report().problem == k_damaged);
    CHECK(sync.report().opened);
    CHECK(sync.report().arrived);

    sync.set_paused(false);
    sync.sync_now();
    REQUIRE(wait_until([&] { return !sync.busy(); }));
    CHECK(sync.report().problem == k_damaged);
    CHECK(o.sent().empty());

    outbox.mend();
    sync.sync_now();
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !sync.busy(); }));
    CHECK(sync.report().problem.empty());
}

TEST_CASE("An edit that cannot be looked for is said, stays marked, and goes once it can", "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    const LoggedWarnings logged;
    // Paused, so what is said is the look's.
    o.sync->set_paused(true);
    wait_for_library_thread(*o.sync);
    o.window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    DamagedTable outbox(o.window, "sync_outbox");
    REQUIRE(wait_until([&] { return !o.sync->report().problem.empty(); }));
    CHECK(o.sync->report().problem == k_damaged);
    CHECK(logged.count({"could not be looked at for edits"}) >= 1);

    outbox.mend();
    CHECK(o.window.query_int("SELECT COUNT(*) FROM sync_outbox", 0) == 1);
    o.sync->set_paused(false);
    REQUIRE(wait_until([&] { return o.sent().size() == 2 && !o.sync->busy(); }));
    CHECK(o.sync->report().problem.empty());
}

TEST_CASE("A library that could not be put online says so, and goes on from where it was", "[librarysync]")
{
    FoundedLibrary o;
    // As one that synced before is left: with nothing marked.
    o.window.exec("DELETE FROM sync_outbox");
    auto options = quick();
    options.watch_edits = false;
    auto sync = std::make_unique<LibrarySync>(o.root, o.uid, o.me, nullptr, options);
    sync->set_paused(true);
    wait_for_library_thread(*sync);
    DamagedTable outbox(o.window, "sync_outbox");
    sync->set_paused(false);
    REQUIRE(wait_until([&] { return !sync->report().problem.empty() && !sync->busy(); }));
    CHECK(sync->report().problem == k_damaged);
    CHECK(o.sent().empty());

    SECTION("at the next sync")
    {
        outbox.mend();
        sync->sync_now();
    }
    SECTION("once it is opened again")
    {
        sync.reset();
        outbox.mend();
        sync = std::make_unique<LibrarySync>(o.root, o.uid, o.me, nullptr, options);
    }
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !sync->busy(); }));
    CHECK(sync->report().problem.empty());
    CHECK(o.window.query_int("SELECT COUNT(*) FROM songs", 0) > 0);
    CHECK(o.window.query_int("SELECT COUNT(*) FROM songs WHERE uid NOT IN "
                             "(SELECT record_key FROM state_records WHERE record_table = 'songs')",
                             -1)
          == 0);
}

TEST_CASE("Changes from another computer are applied, and said by record", "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(church.sync().sent.size() == 1);

    // The laptop's copy: its store holds what the link would have brought.
    seventhslide::test::TempDir dir;
    const auto root = dir.path / "laptop";
    Identity laptop{named("laptop", "Laptop")};
    auto sync = std::make_unique<LibrarySync>(root, church.uid, laptop, nullptr, quick());
    seventhslide::sync::Changed changed;
    QObject::connect(sync.get(), &LibrarySync::applied,
                     [&](const seventhslide::sync::Changed& c) { changed.add(c); });
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_list(church, sync->store());
    copy_files(church.store, sync->store(), Numbered::Changes);
    sync->schedule_sync();
    REQUIRE(wait_until([&] { return sync->report().arrived && !changed.empty(); }));
    // Each song by its uid, so a window reads again only those.
    std::set<std::string> songs;
    for (auto q = seventhslide::db::exec(church.db, QStringLiteral("SELECT uid FROM songs"), {}, "uids");
         q.next();) {
        songs.insert(q.value(0).toString().toStdString());
    }
    REQUIRE_FALSE(songs.empty());
    CHECK_FALSE(changed.whole("songs"));
    CHECK(changed.keys("songs") == songs);
    CHECK(changed.touches("services"));
    CHECK(sync->report().files_applied == 2);
    // Its media is not here yet: said, for the link to fetch.
    CHECK(sync->missing_media().size() == 3);
    CHECK(sync->report().arrived);
    // One that comes through the link is no longer missing.
    sync->media_arrived(sync->missing_media().front().path);
    CHECK(sync->missing_media().size() == 2);
    sync.reset();

    auto db = Database::open_file(seventhslide::library::database_file(root));
    seventhslide::test::check_same_records(db, church.db);
}

TEST_CASE("Joining waits while the library's files go on coming, and not once they stop", "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::test::TempDir dir;
    Identity laptop{named("laptop", "Laptop")};
    // The link is never done: a large snapshot still coming, or stalled.
    auto options = quick();
    options.join_wait_ms = 1000;
    auto sync = std::make_unique<LibrarySync>(dir.path / "laptop", church.uid, laptop, [] { return heard(false); }, options);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_list(church, sync->store());
    copy_files(church.store, sync->store(), Numbered::Changes);
    sync->schedule_sync();
    QElapsedTimer timer;
    timer.start();
    SECTION("files still coming")
    {
        // Something comes every few tenths of a second, for three times as
        // long as it would wait with nothing.
        qint64 last = 0;
        while (timer.elapsed() < 3000) {
            last = timer.elapsed();
            sync->files_coming();
            run_events_for(200);
            REQUIRE_FALSE(sync->report().arrived);
        }
        // Then nothing: it joins once the wait is up.
        REQUIRE(wait_until([&] { return sync->report().arrived; }));
        CHECK(timer.elapsed() >= last + options.join_wait_ms);
    }
    SECTION("nothing coming")
    {
        REQUIRE(wait_until([&] { return sync->report().arrived; }));
        CHECK(timer.elapsed() >= options.join_wait_ms);
        CHECK(timer.elapsed() < 3000);
    }
    CHECK(sync->report().files_applied == static_cast<int>(church.store.sequences(Numbered::Changes, "church").size()));
}

TEST_CASE("Nothing but sync writes a library before it has arrived: a signage machine heard while it comes "
          "does not stop the join",
          "[librarysync][signage]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::test::TempDir dir;
    const auto root = dir.path / "laptop";
    Identity laptop{named("laptop", "Laptop")};
    // The link has files on their way until this test says, and the wait for
    // them never runs out: the join waits.
    const auto busy = std::make_shared<std::atomic<bool>>(true);
    auto options = quick();
    const auto start = std::chrono::steady_clock::now();
    options.clock = [start] { return start; };
    auto sync = std::make_unique<LibrarySync>(root, church.uid, laptop, [busy] { return heard(!busy->load()); }, options);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_list(church, sync->store());
    copy_files(church.store, sync->store(), Numbered::Changes);
    // Read again, as the link has it read once it stored them.
    bool read = false;
    QObject reading;
    sync->files().refresh(&reading, [&] { read = true; });
    REQUIRE(wait_until([&] { return read; }));
    sync->schedule_sync();
    // An editor on the list already, as a status heard now finds it.
    const auto list = sync->members();
    REQUIRE(list.has_value());
    REQUIRE(list->find(machine_of("laptop")) != nullptr);
    CHECK(list->find(machine_of("laptop"))->role == Role::Editor);

    SECTION("what a signage machine has")
    {
        sync->record_machine(foyer_screen());
        wait_for_library_thread(*sync);
    }
    SECTION("a Send")
    {
        CHECK_THAT(send_stop(*sync), ContainsSubstring("not all arrived"));
    }
    CHECK_FALSE(sync->report().arrived);
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_machines") == 0);
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_sends") == 0);

    // The files have come: it joins, and the library has arrived.
    busy->store(false);
    sync->schedule_sync();
    REQUIRE(wait_until([&] {
        const auto report = sync->report();
        return report.arrived || !report.problem.empty();
    }));
    CHECK(sync->report().problem.empty());
    REQUIRE(sync->report().arrived);
    // From now on what a machine has is written.
    const auto foyer = "SELECT COUNT(*) FROM signage_machines WHERE machine_id = 'foyer'";
    REQUIRE(count_in(root, foyer) == 0);
    sync->record_machine(foyer_screen());
    wait_for_library_thread(*sync);
    CHECK(count_in(root, foyer) == 1);
}

TEST_CASE("A library joined with nothing yet to take in has not arrived, and is written by nothing but sync",
          "[librarysync][signage]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::test::TempDir dir;
    const auto root = dir.path / "laptop";
    Identity laptop{named("laptop", "Laptop")};
    auto sync = std::make_unique<LibrarySync>(root, church.uid, laptop, nullptr, quick());
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    // The member list alone: joined, with no snapshot or change file to take.
    bring_list(church, sync->store());
    sync->schedule_sync();
    REQUIRE(wait_until([&] {
        const auto report = sync->report();
        return report.end.has_value();
    }));
    REQUIRE(sync->report().end == End::Arriving);
    REQUIRE_FALSE(sync->report().arrived);
    // It offers a computer joining no size of its own yet.
    CHECK(sync->size() == 0);

    sync->record_machine(foyer_screen());
    wait_for_library_thread(*sync);
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_machines") == 0);
    CHECK_THAT(send_stop(*sync), ContainsSubstring("not all arrived"));
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_sends") == 0);
}

TEST_CASE("A library is held where this computer founded or joined it under its id there, and that id is forgotten "
          "when let go of for good",
          "[librarysync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()},
                                      node_options(machines, dir.path / "node"));
    const std::string uid(32, 'a');
    const auto root = dir.path / "library";
    auto* founding = node.hold_new(uid, root);
    REQUIRE(founding != nullptr);
    const auto machine = founding->machine();
    MemberLog(founding->store(), node.identity(uid), uid).found(k_passphrase, k_quick);
    node.let_go(uid);
    CHECK(node.hold(uid, root) != nullptr);

    // A copy of the folder from before it founded it there: not held.
    node.let_go(uid);
    std::filesystem::remove_all(seventhslide::library::sync_root(root) / "members" / machine);
    CHECK(node.hold(uid, root) == nullptr);
    CHECK(node.library(uid) == nullptr);

    // Let go of for good: its id there is forgotten.
    node.forget(uid);
    CHECK_FALSE(machines.machine_id_in(uid).has_value());
    seventhslide::library::MachineStore reread(dir.path / "node");
    reread.load();
    CHECK_FALSE(reread.machine_id_in(uid).has_value());
}

TEST_CASE("A library whose list has this computer's id under another key is not held, until the key is back",
          "[librarysync]")
{
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    const auto options = node_options(machines, dir.path / "node");
    const Identity before{named("laptop", "Laptop")};
    const Identity after{before.machine, "Laptop", SigningKey::generate()};
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto root = dir.path / "library";
    const auto& uid = church.uid;
    // Joined by its first key, its list not come yet.
    std::string machine;
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    {
        seventhslide::link::SyncNode node(before, options);
        auto* joining = node.hold_joining(seventhslide::sync::read_invite(code).invite, root);
        REQUIRE(joining != nullptr);
        machine = joining->machine();
        MemberLog(joining->store(), node.identity(uid), uid).join(seventhslide::sync::read_invite(code));
    }
    seventhslide::link::SyncNode node(after, options);
    // The church's list comes, and the join goes to it.
    const auto trade_lists = [&] {
        FolderStore store(seventhslide::library::sync_root(root));
        seventhslide::sync::SyncStore* joiner = &store;
        seventhslide::sync::SyncStore* at_church = &church.store;
        for (const auto& [from, to] : {std::pair{joiner, at_church}, std::pair{at_church, joiner}}) {
            for (const auto& m : entry_machines(*from)) {
                const auto there = entry_numbers(*to, m);
                for (const auto n : entry_numbers(*from, m)) {
                    if (std::ranges::find(there, n) == there.end()) {
                        keep_entry(*to, entry_text(*from, m, n));
                    }
                }
            }
        }
    };

    SECTION("on the list under its first key")
    {
        // No list says so yet.
        CHECK(node.hold(uid, root) != nullptr);
        CHECK_FALSE(node.not_held(uid).has_value());
        node.let_go(uid);
        trade_lists();
        CHECK(node.hold(uid, root) == nullptr);
        CHECK(node.not_held(uid) == seventhslide::link::SyncNode::NotHeld::AnotherKey);
        CHECK(node.library(uid) == nullptr);
        CHECK(machines.machine_id_in(uid) == machine);

        // The key put back: held as it was.
        seventhslide::link::SyncNode again(before, options);
        auto* held = again.hold(uid, root);
        REQUIRE(held != nullptr);
        CHECK(held->machine() == machine);
        CHECK_FALSE(again.not_held(uid).has_value());
        // Off the list by its own key: held, to say it was removed.
        again.let_go(uid);
        church.members().remove(machine, founded.admin);
        trade_lists();
        CHECK(again.hold(uid, root) != nullptr);
        // Joined anew under the key it has: held under the new id.
        auto* anew = node.hold_new(uid, dir.path / "again");
        REQUIRE(anew != nullptr);
        CHECK_FALSE(node.not_held(uid).has_value());
    }
    SECTION("not on the list")
    {
        // Its join is refused: no computer of the list's under its id.
        church.members().withdraw_invite(seventhslide::sync::read_invite(code).invite.id, founded.admin);
        trade_lists();
        FolderStore store(seventhslide::library::sync_root(root));
        const auto list = seventhslide::sync::read_members(store, uid);
        REQUIRE(list.founded());
        REQUIRE(list.find(machine) == nullptr);
        CHECK(node.hold(uid, root) != nullptr);
        CHECK_FALSE(node.not_held(uid).has_value());
    }
}

TEST_CASE("A library whose list cannot be read is not held, and the node goes on with the others", "[librarysync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    const auto options = node_options(machines, dir.path / "node");
    const std::string broken(32, 'a');
    const std::string fine(32, 'b');
    const Identity me{named("laptop", "Laptop")};
    {
        seventhslide::link::SyncNode node(me, options);
        for (const auto& uid : {broken, fine}) {
            auto* founding = node.hold_new(uid, dir.path / uid);
            REQUIRE(founding != nullptr);
            MemberLog(founding->store(), node.identity(uid), uid).found(k_passphrase, k_quick);
        }
    }
    // An entry of another computer's that no read gets.
    const auto entry =
        seventhslide::test::unread_entry(seventhslide::library::sync_root(dir.path / broken) / "members");
    std::filesystem::create_directories(entry);
    seventhslide::link::SyncNode node(me, options);
    CHECK(node.hold(broken, dir.path / broken) == nullptr);
    CHECK(node.not_held(broken) == seventhslide::link::SyncNode::NotHeld::Unreadable);
    CHECK(machines.machine_id_in(broken).has_value());
    CHECK(node.hold(fine, dir.path / fine) != nullptr);
    node.reach().check();
    CHECK(node.library_uids() == std::vector<std::string>{fine});

    std::filesystem::remove_all(entry.parent_path());
    // Nor one whose list cannot be looked into: a file where it was.
    const auto members = seventhslide::library::sync_root(dir.path / broken) / "members";
    std::filesystem::rename(members, dir.path / "members");
    seventhslide::test::write_file_bytes(members, "");
    CHECK(node.hold(broken, dir.path / broken) == nullptr);
    CHECK(node.not_held(broken) == seventhslide::link::SyncNode::NotHeld::Unreadable);
    std::filesystem::remove(members);
    std::filesystem::rename(dir.path / "members", members);
    CHECK(node.hold(broken, dir.path / broken) != nullptr);
    CHECK_FALSE(node.not_held(broken).has_value());
}

TEST_CASE("Sync goes on without an addresses file it cannot read, and leaves it as it is", "[librarysync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    const auto options = node_options(machines, dir.path / "node");
    const auto file = options.data / "sync_addresses.json";
    const std::string computer(64, 'e');
    const std::vector<std::string> at{"home.example.org:8766"};
    for (const std::string bytes : {"{", "{}", R"({"format": 2, "computers": []})", R"({"format": 99, "computers": {}})",
                                    R"({"format": 2, "computers": {}, "typed": []})",
                                    R"({"format": 2, "computers": {}, "invites": 7})"}) {
        CAPTURE(bytes);
        seventhslide::test::write_file_bytes(file, bytes);
        seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()}, options);
        CHECK(node.reach().store_file().refusing());
        node.reach().set_typed_addresses(computer, at);
        CHECK(node.reach().typed_addresses(computer) == at);  // for this run
        CHECK(seventhslide::test::file_bytes(file) == bytes);
    }
    std::filesystem::remove(file);
    {
        seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()}, options);
        node.reach().set_typed_addresses(computer, at);
    }
    seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()}, options);
    CHECK_FALSE(node.reach().store_file().refusing());
    CHECK(node.reach().typed_addresses(computer) == at);
}

TEST_CASE("A large join through the node keeps waiting while its snapshot's parts come", "[librarysync][hardening]")
{
    // All the waits below together: a stall is said before ctest stops it.
    const seventhslide::test::Deadline deadline(240000);
    Computer church{"church", "Church PC"};
    // Some 18 MB of songs: several change files, several parts.
    church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 9000) "
                   "INSERT INTO songs (id, title, lyrics) SELECT 1000 + i, 'Hymn ' || i, "
                   "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
    const auto founded = put_online(church);
    church.snapshot();
    REQUIRE(church.store.parts().size() >= 3);
    // The church's link reads each file it sends only when this test lets it,
    // once it has read each change file and snapshot through for itself
    // (``Vouches``): through a store of its own, by a plan that then holds
    // its reads of whole files, one turn for all three kinds.
    const auto reads = std::make_shared<FaultPlan>();
    church.share(church.uid, std::make_shared<FaultStore>(church.root.path / "sync", reads));
    const auto files_read = [&] {
        return reads->done(StoreOp::Read, "changes/") + reads->done(StoreOp::ReadSnapshot)
               + reads->done(StoreOp::ReadPart);
    };
    auto vouched = church.store.snapshots().size();
    for (const auto& machine : church.store.machines(Numbered::Changes)) {
        vouched += church.store.sequences(Numbered::Changes, machine).size();
    }
    REQUIRE(wait_until([&] { return files_read() == static_cast<int>(vouched); }, deadline.left()));
    const std::vector<int> holds{
        reads->add({.ops = {StoreOp::Read}, .under = "changes/", .fault = Fault::Held}),
        reads->add({.ops = {StoreOp::ReadSnapshot}, .fault = Fault::Held}),
        reads->add({.ops = {StoreOp::ReadPart}, .fault = Fault::Held}),
    };
    const auto release = qScopeGuard([&] {
        reads->clear();
        church.link.shared().files.waitForDone();
    });

    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    auto options = node_options(machines, dir.path / "node");
    // The node's wait to join goes by a clock this test moves on, and each
    // time the node looks at it is counted.
    auto now = std::chrono::steady_clock::now();
    int looked = 0;
    options.library.clock = [&] {
        ++looked;
        return now;
    };
    std::filesystem::create_directories(options.data);
    seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()}, options);
    const auto invite =
        seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin));
    auto* joining = node.hold_joining(invite.invite, dir.path / "laptop");
    REQUIRE(joining != nullptr);
    auto& lib = *joining;
    CHECK(machines.machine_id_in(church.uid) == lib.machine());
    CHECK(lib.machine() != node.identity().machine);
    MemberLog(lib.store(), node.identity(church.uid), church.uid).join(invite);
    const auto read = seventhslide::sync::member_list(lib.store(), church.uid);
    REQUIRE(read.now() != nullptr);
    const auto own = seventhslide::sync::own_invite(*read.now(), lib.machine());
    REQUIRE(own.has_value());

    int came = 0;
    QObject hearing;
    QObject::connect(&node.link(), &seventhslide::link::Link::files_coming, &hearing, [&](const std::string& uid) {
        came += uid == church.uid ? 1 : 0;
    });
    node.link().connect_to(QStringLiteral("127.0.0.1"), church.port(), church.key(), {{church.uid, own->entry}});
    // The church sends one file at a time, as this test lets it, each once
    // the one before has begun to come. Between them half the node's wait
    // passes on its clock, once it waits, and the node looks; no other time
    // counts, however slow this computer. It never goes a whole wait without
    // hearing that more is coming, and it waits twice that or more.
    const auto have_all = [&] { return lib.store().snapshots() == church.store.snapshots(); };
    const auto half = std::chrono::milliseconds(options.library.join_wait_ms / 2);
    std::optional<std::chrono::steady_clock::time_point> waiting_since;
    int files = 0;
    int waited_from = 0;
    bool early = false;
    std::string problem;
    while (!have_all()) {
        const int read_before = files_read();
        reads->let(1);
        ++files;
        REQUIRE(wait_until([&] { return have_all() || files_read() > read_before; }, deadline.left()));
        const int read_at = came;
        REQUIRE(wait_until([&] { return have_all() || came > read_at; }, deadline.left()));
        // Before it waits, a sync it was asked for (as each file is stored)
        // is let begin before the next file: then it waits from early on,
        // and as many files come while it waits, however slow this computer.
        if (!waiting_since) {
            REQUIRE(wait_until([&] { return have_all() || looked > 0 || !lib.busy(); }, deadline.left()));
        }
        if (looked > 0 && !waiting_since) {
            waiting_since = now;
            waited_from = files;
        }
        if (waiting_since) {
            now += half;
            const int looked_before = looked;
            REQUIRE(wait_until(
                [&] {
                    const auto report = lib.report();
                    return have_all() || looked > looked_before || report.arrived || !report.problem.empty();
                },
                deadline.left()));
        }
        const auto report = lib.report();
        if (!early && (report.arrived || !report.problem.empty())) {
            early = true;
            problem = report.problem;
        }
    }
    // Every read was held: none was the window's, which is never held.
    for (const int hold : holds) {
        CHECK(reads->passed(hold) == 0);
    }
    reads->clear();
    INFO("church: " << why(church) << "; problem: " << problem << "; files sent: " << files
                    << "; waiting from file " << waited_from);
    REQUIRE(waiting_since.has_value());
    CHECK(now - *waiting_since > 2 * std::chrono::milliseconds(options.library.join_wait_ms));
    CHECK_FALSE(early);
    // Then it joins.
    REQUIRE(wait_until([&] { return lib.report().arrived; }, deadline.left()));
    CHECK(lib.report().problem.empty());
}

TEST_CASE("A computer that joined by a snapshot invites and removes by all that it holds, more than it has files of",
          "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().files_sent == 1);
    // One that was never heard from: no file is let go of for its sake.
    MemberLog(church.store, named("pew", "Pew"), church.uid)
        .join(seventhslide::sync::read_invite(church.members().invite(Role::Viewer, k_expires, founded.admin)));
    church.changed();
    church.snapshot();
    seventhslide::test::TempDir dir;
    const auto root = dir.path / "laptop";
    const Identity laptop{named("laptop", "Laptop")};
    LibrarySync sync(root, church.uid, laptop, nullptr, quick());
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync.store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_list(church, sync.store());
    copy_snapshots(church.store, sync.store());
    sync.schedule_sync();
    REQUIRE(wait_until([&] { return sync.report().arrived && !sync.busy(); }));
    REQUIRE(sync.store().sequences(Numbered::Changes, "church").empty());
    REQUIRE(sync.store().dropped_through("church") == 0);
    REQUIRE(count_of(sync.held_files(), "church") == 2);

    const auto done = [&](nlohmann::json request) {
        std::optional<nlohmann::json> got;
        request["password"] = k_passphrase;
        sync.admin(std::move(request), [&](const nlohmann::json& reply) { got = reply; });
        REQUIRE(wait_until([&] { return got.has_value(); }));
        INFO(got->dump());
        REQUIRE(got->value("ok", false));
        return *got;
    };
    const auto invited = done({{"action", "invite"}, {"role", "editor"}});
    // One more of the church's came, and is not folded in yet: it counts too.
    church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().files_sent == 1);
    sync.set_paused(true);
    sync.store().write(Numbered::Changes, "church", 3, church.store.read(Numbered::Changes, "church", 3));
    done({{"action", "remove"}, {"computer", "church"}});
    const auto list = seventhslide::sync::read_members(sync.store(), church.uid);
    REQUIRE(list.find("church")->removed);
    CHECK(seventhslide::sync::Gate(list).counted("church") == 3);

    // A third computer has all of it, of what the laptop has.
    sync.set_paused(false);
    sync.sync_now();
    REQUIRE(wait_until([&] { return count_of(sync.held_files(), "church") == 3 && !sync.busy(); }));
    const auto third = dir.path / "tablet";
    const Identity tablet{named("tablet", "Tablet")};
    LibrarySync other(third, church.uid, tablet, nullptr, quick());
    MemberLog(other.store(), tablet, church.uid)
        .join(seventhslide::sync::read_invite(invited["code"].get<std::string>()));
    copy_member_entries(sync.store(), other.store());
    copy_snapshots(sync.store(), other.store());
    copy_files(sync.store(), other.store(), Numbered::Changes);
    other.schedule_sync();
    REQUIRE(wait_until([&] { return other.report().arrived && !other.busy(); }));
    CHECK(count_of(other.held_files(), "church") == 3);
    CHECK(count_in(third, "SELECT COUNT(*) FROM songs WHERE key = 'B'") == 1);
}

TEST_CASE("A computer whose library cannot be opened signs for nothing it holds", "[librarysync]")
{
    FoundedLibrary o;
    std::filesystem::create_directories(o.dir.path / "damaged");
    std::filesystem::copy(o.root / "sync", o.dir.path / "damaged" / "sync", std::filesystem::copy_options::recursive);
    std::ofstream(seventhslide::library::database_file(o.dir.path / "damaged"), std::ios::binary)
        << std::string(8192, 'x');
    LibrarySync sync(o.dir.path / "damaged", o.uid, o.me, nullptr, quick());
    REQUIRE(wait_until([&] { return !sync.report().problem.empty(); }));
    REQUIRE_FALSE(sync.report().opened);
    std::optional<nlohmann::json> got;
    sync.admin({{"action", "invite"}, {"role", "editor"}, {"password", k_passphrase}},
               [&](const nlohmann::json& reply) { got = reply; });
    REQUIRE(wait_until([&] { return got.has_value(); }));
    CHECK_FALSE(got->value("ok", true));
    CHECK_THAT(got->value("error", std::string()), ContainsSubstring("could not be opened on this computer"));
}

TEST_CASE("Old files go once every member has said it has them, and what each said is kept",
          "[librarysync][housekeeping]")
{
    HeldBack o;
    auto& sync = o.sync;
    auto& store = o.store;
    auto& faults = o.faults;

    o.make_sync();
    o.share();
    o.edit_and_snapshot();

    // The laptop, never heard from, holds them.
    sync->sync_now();
    REQUIRE(wait_until([&] { return !sync->busy(); }));
    CHECK(store.sequences(Numbered::Changes, "church").size() == 2);
    sync->heard_progress(machine_of("laptop"), {{"church", 2}});
    // It says it has them, but what went cannot be noted (its folder takes no
    // new file): they stay, and the library syncs all the same.
    {
        const auto no_new_file = faults->scoped(
            {.ops = {StoreOp::DropChangesThrough}, .under = "changes/church/", .fault = Fault::WriteFails});
        sync->sync_now();
        REQUIRE(wait_until([&] { return faults->fired(no_new_file.ids().front()) > 0 && !sync->busy(); }));
        CHECK(sync->report().end == End::Synced);
        CHECK(store.sequences(Numbered::Changes, "church").size() == 2);
    }
    // It can: they go.
    sync->sync_now();
    REQUIRE(wait_until([&] { return store.sequences(Numbered::Changes, "church").empty(); }));
    CHECK(store.dropped_through("church") == 2);
    CHECK(count_of(sync->held_files(), "church") == 2);

    // What it said is kept, for after a restart.
    sync.reset();
    const auto kept = nlohmann::json::parse(std::ifstream(seventhslide::library::sync_root(o.root) / "progress.json"));
    CHECK(kept[machine_of("laptop")]["applied"]["church"] == 2);
}

namespace {

/// ``who``, with all ``store`` has, makes each of ``edits`` and sends it to
/// ``store``: a change file for each is put there.
void send_edits(FolderStore& store, const std::string& uid, const Identity& who,
                const std::vector<std::string>& edits)
{
    seventhslide::test::TempDir there;
    FolderStore theirs(there.path / "sync");
    copy_member_entries(store, theirs);
    copy_files(store, theirs, Numbered::Changes);
    auto db = new_library();
    seventhslide::sync::SyncPass pass(db, theirs, uid, who,
                                      {.media = there.path / "media",
                                       .pieces = seventhslide::sync::PieceHashes(there.path / "pieces")});
    REQUIRE(pass.run({.settled = true}).arrived);
    for (const auto& edit : edits) {
        db.exec(edit);
        REQUIRE(pass.run({.settled = true}).files_sent == 1);
    }
    copy_files(theirs, store, Numbered::Changes);
}
}  // namespace

TEST_CASE("Of a removed computer's files here already, those its removal does not count are not taken in",
          "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    Identity pew{named("pew", "Pew PC")};
    o.add_member(pew);
    send_edits(o.store, o.uid, pew,
               {"UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'",
                "UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'"});
    // The admin's computer had the first of them.
    seventhslide::sync::MemberLog(o.store, o.me, o.uid)
        .remove(pew.machine, {{"church", 1}, {pew.machine, 1}}, o.founded.admin);
    o.sync->sync_now();
    REQUIRE(wait_until([&] { return count_of(o.sync->held_files(), pew.machine) > 0 && !o.sync->busy(); }));
    CHECK(count_of(o.sync->held_files(), pew.machine) == 1);
    CHECK(count_in(o.root, "SELECT COUNT(*) FROM songs WHERE key = 'A'") == 1);
}

namespace {

/// ``FoundedLibrary`` synced by what a test says the computers connected said.
struct Told : FoundedLibrary {
    seventhslide::link::HeardOf now;
    LibrarySync::Options options{quick()};
    std::shared_ptr<FaultPlan> faults{std::make_shared<FaultPlan>()};
    std::unique_ptr<LibrarySync> sync;
    int turns = 0;

    Told()
    {
        options.watch_edits = false;  // nothing else asks for a sync
        options.store = seventhslide::test::faulty(faults);
    }
    Told(const Told&) = delete;
    Told& operator=(const Told&) = delete;
    ~Told() { faults->clear(); }
    void start()
    {
        sync = std::make_unique<LibrarySync>(root, uid, me, [this] { return now; }, options);
        QObject::connect(sync.get(), &LibrarySync::turn_ended, [this] { ++turns; });
    }
    void run_out() { REQUIRE(wait_until([&] { return !sync->busy(); })); }
};

}  // namespace

TEST_CASE("No sync runs until every computer connected has said what it has, and then the one held back does",
          "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.now.yet_to_say = true;
    o.start();
    REQUIRE(wait_until([&] { return o.sync->report().opened; }));
    o.sync->sync_now();
    CHECK(o.sync->busy());  // Sync Now waits for it too
    run_events_for(1500);
    CHECK(o.turns == 0);
    CHECK(o.sent().empty());
    SECTION("it says what it has")
    {
        o.now.yet_to_say = false;
        o.sync->heard_from();
    }
    SECTION("its connection ends, which says nothing here") { o.now = seventhslide::link::HeardOf{.heard = {.settled = true}}; }
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    CHECK(o.turns == 1);
}

TEST_CASE("A sync that ran while more was to come runs once more when it is here, however often a computer comes "
          "and goes",
          "[librarysync]")
{
    Told o;
    o.now = heard(false);
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1; }));
    CHECK_FALSE(o.sync->report().settled);

    SECTION("it is here")
    {
        o.now = heard(true);
        CHECK(o.sync->busy());
        o.run_out();
        CHECK(o.turns == 2);
        CHECK(o.sync->report().settled);
    }
    SECTION("here while paused, it goes on after the pause")
    {
        o.sync->set_paused(true);
        o.now = heard(true);
        o.sync->heard_from();
        run_events_for(1200);
        CHECK(o.turns == 1);
        o.sync->set_paused(false);
        o.run_out();
        CHECK(o.turns == 2);
    }
    SECTION("a computer that connects and leaves again and again")
    {
        for (int i = 0; i < 20; ++i) {
            o.now = i % 2 == 0 ? seventhslide::link::HeardOf{} : heard(false);
            o.sync->heard_from();
            run_events_for(50);
        }
        CHECK(o.turns == 1);
        for (int i = 0; i < 20; ++i) {
            o.now = heard(i % 2 == 0);
            o.sync->heard_from();
            run_events_for(50);
        }
        o.run_out();
        CHECK(o.turns == 2);
    }
    CHECK(o.sent().size() == 1);
}

TEST_CASE("A change that could not be read just now shows after a moment, with nothing else happening", "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::test::TempDir dir;
    const auto root = dir.path / "laptop";
    const Identity laptop{named("laptop", "Laptop")};
    const auto faults = std::make_shared<FaultPlan>();
    auto options = quick();
    options.watch_edits = false;
    options.store = seventhslide::test::faulty(faults);
    LibrarySync sync(root, church.uid, laptop, nullptr, options);
    int turns = 0;
    QObject::connect(&sync, &LibrarySync::turn_ended, [&] { ++turns; });
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync.store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_list(church, sync.store());
    copy_files(church.store, sync.store(), Numbered::Changes);
    sync.schedule_sync();
    REQUIRE(wait_until([&] { return sync.report().arrived && !sync.busy(); }));
    CHECK_FALSE(sync.report().unread);

    church.db.exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(church.sync().sent.size() == 1);
    const auto file = "changes/church/" + std::to_string(church.store.sequences(Numbered::Changes, "church").back());
    copy_files(church.store, sync.store(), Numbered::Changes);
    const auto shown = [&] {
        return count_in(root, "SELECT COUNT(*) FROM services WHERE name = 'Divine Service'") > 0;
    };
    turns = 0;
    SECTION("read the next time")
    {
        const int rule = faults->add({.ops = {StoreOp::Read}, .under = file, .stores = {StoreRole::Library}, .times = 1,
                                      .fault = Fault::Unreadable});
        sync.schedule_sync();
        REQUIRE(wait_until([&] { return turns == 1 && !sync.busy(); }));
        CHECK(faults->fired(rule) == 1);
        CHECK_FALSE(shown());
        CHECK(sync.report().unread);
        CHECK(sync.report().problem.empty());
        CHECK(wait_until(shown, scaled(5000)));
        REQUIRE(wait_until([&] { return !sync.busy(); }));
        CHECK(turns == 2);
        CHECK_FALSE(sync.report().unread);
    }
    SECTION("never read: tried less and less often, and nothing is written")
    {
        const auto fault = faults->scoped({.ops = {StoreOp::Read}, .under = file, .fault = Fault::Unreadable});
        int wrote = 0;
        QObject::connect(&sync, &LibrarySync::wrote, [&] { ++wrote; });
        QElapsedTimer since;
        since.start();
        sync.schedule_sync();
        REQUIRE(wait_until([&] { return turns == 3 && !sync.busy(); }, scaled(15000)));
        CHECK(since.elapsed() >= 6000);  // 2 s, then 4 s
        CHECK(sync.report().end == End::Synced);
        CHECK(sync.report().problem.empty());
        CHECK(wrote == 0);
        CHECK_FALSE(shown());
    }
}

TEST_CASE("A snapshot that the connections could not read just now is among what is here after a moment",
          "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.options.snapshot_after = 1;
    const int rule = o.faults->add({.ops = {StoreOp::ReadSnapshot}, .stores = {StoreRole::Link}, .times = 1,
                                    .fault = Fault::Unreadable});
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
    CHECK(o.store.snapshots().size() == 1);
    CHECK(o.faults->fired(rule) == 1);
    CHECK(o.sync->files().view()->snapshots.empty());
    CHECK(wait_until([&] { return o.sync->files().view()->snapshots.size() == 1; }, scaled(5000)));
}

TEST_CASE("Another computer that waits for something new asks for a sync, once", "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
    CHECK(o.store.snapshots().empty());
    o.now.heard.waits = {{"church", 1}};
    for (int i = 0; i < 5; ++i) {
        o.sync->heard_from();
        run_events_for(50);
    }
    o.run_out();
    CHECK(o.turns == 2);
    // What it waits for goes by a snapshot.
    CHECK(o.store.snapshots().size() == 1);
    o.sync->heard_from();
    run_events_for(500);
    CHECK(o.turns == 2);
}

TEST_CASE("A computer that let go of files the library lacks has it sync, once for each", "[librarysync]")
{
    Told o;
    const Identity laptop{named("laptop", "Laptop")};
    o.add_member(laptop);
    o.now = heard(true);
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
    CHECK(o.sync->report().waits.empty());
    // It comes and goes.
    for (int i = 0; i < 5; ++i) {
        o.now.heard.let_go = i % 2 == 0 ? seventhslide::sync::FileCounts{{laptop.machine, 1}}
                                        : seventhslide::sync::FileCounts{};
        o.sync->heard_from();
        run_events_for(50);
    }
    REQUIRE(wait_until([&] { return !o.sync->report().waits.empty() && !o.sync->busy(); }));
    CHECK(o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 1}});
    const auto turns = o.turns;
    CHECK(turns <= 3);
    o.now.heard.let_go = {{"church", 1}, {laptop.machine, 1}};  // the first is held
    o.sync->heard_from();
    run_events_for(500);
    CHECK(o.turns == turns);
    o.now.heard.let_go[laptop.machine] = 2;
    o.sync->heard_from();
    REQUIRE(wait_until([&] { return o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 2}}; }));
}

TEST_CASE("A member list entry read badly for once, or damaged after it was read, stops no library for good",
          "[librarysync]")
{
    Told o;
    o.now = heard(true);
    SECTION("read badly once, as the library is opened")
    {
        const int rule = o.faults->add({.under = "members/church/", .times = 1, .fault = Fault::MisRead});
        o.start();
        REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
        CHECK(o.sync->report().problem.empty());
        CHECK(o.faults->fired(rule) == 1);
    }
    SECTION("damaged on the disk once it had been read")
    {
        o.start();
        REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
        const auto name = o.store.entries().front();
        const auto whole = o.store.read_entry(name);
        seventhslide::test::write_file_bytes(seventhslide::library::sync_root(o.root) / "members" / name.machine
                                                 / seventhslide::test::entry_file_name(name.sequence, name.digest),
                                             "{");
        const auto turns = o.turns;
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns > turns && !o.sync->busy(); }));
        CHECK(o.sync->report().problem.empty());
        CHECK(wait_until([&] { return o.sync->files().view()->members.now() != nullptr; }));
        // Started again, it is lost, until another computer gives it.
        o.start();
        REQUIRE(wait_until([&] { return o.sync->report().end == End::ListUnreadable; }));
        CHECK(wait_until([&] { return o.sync->files().view()->members.lost(); }));
        seventhslide::sync::EntryGate gate(o.sync->store(), o.uid, o.me.machine);
        gate.check(name.digest, whole);
        gate.keep();
        REQUIRE(wait_until([&] { return o.sync->report().end == End::Synced; }));
        CHECK(o.sync->report().problem.empty());
        CHECK(wait_until([&] { return o.sync->files().view()->members.now() != nullptr; }));
    }
}

TEST_CASE("A member list that could not be read for a while is read again with nobody connected, where the list alone "
          "is kept too",
          "[librarysync]")
{
    Told o;
    o.options.list_only = GENERATE(false, true);
    o.now.heard.settled = true;
    o.start();
    REQUIRE(wait_until([&] { return o.turns > 0 && !o.sync->busy(); }));
    // In a pause too: reading it moves nothing.
    o.sync->set_paused(GENERATE(false, true));
    int readable = 0;
    QObject::connect(o.sync.get(), &LibrarySync::listReadable, [&] { ++readable; });
    const auto list = [&] { return o.sync->files().view()->members.now(); };
    REQUIRE(list() != nullptr);
    {
        // Read by nothing of the library's own: as a computer that comes and goes has it read.
        const auto fault =
            o.faults->scoped({.ops = {StoreOp::Machines}, .under = "members/", .fault = Fault::Unreadable});
        o.sync->files().refresh();
        REQUIRE(wait_until([&] { return list() == nullptr; }));
    }
    CHECK(wait_until([&] { return list() != nullptr && readable == 1; }));
}

TEST_CASE("A library syncs now and then with nothing new", "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.options.now_and_then_ms = 700;
    o.start();
    REQUIRE(wait_until([&] { return o.turns >= 3; }));
    CHECK(o.sent().size() == 1);
}

TEST_CASE("A library says that its first share is under way, and no longer however that ends", "[librarysync]")
{
    Told o;
    o.now = heard(true);
    std::vector<bool> said;
    const auto listen = [&] {
        QObject::connect(o.sync.get(), &LibrarySync::reportChanged, [&] {
            if (const bool now = o.sync->report().first_share; said.empty() || said.back() != now) {
                said.push_back(now);
            }
        });
    };
    SECTION("well")
    {
        o.start();
        listen();
        REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
        CHECK(o.sync->report().shared);
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 2; }));
        CHECK(said == std::vector<bool>{false, true, false});
    }
    SECTION("on a full disk, and again once there is room")
    {
        auto full = o.faults->scoped({.ops = {StoreOp::Write}, .under = "changes/", .fault = Fault::WriteFails});
        o.start();
        listen();
        REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
        CHECK_FALSE(o.sync->report().problem.empty());
        CHECK_FALSE(o.sync->report().first_share);
        CHECK_FALSE(o.sync->report().holds_long);
        CHECK_FALSE(o.sync->report().shared);
        // It can be edited, and what is written goes with the rest.
        o.window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
        full.end();
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
        CHECK(o.sync->report().problem.empty());
        CHECK_FALSE(o.sync->report().unsent);
        CHECK(said == std::vector<bool>{false, true, false, true, false});
    }
    SECTION("and by itself a while later")
    {
        auto full = o.faults->scoped({.ops = {StoreOp::Write}, .under = "changes/", .fault = Fault::WriteFails});
        o.start();
        REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
        REQUIRE_FALSE(o.sync->report().problem.empty());
        full.end();
        REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }, scaled(20000)));
        CHECK(o.sync->report().problem.empty());
    }
}

TEST_CASE("A library let go of ends its sync at the next step, and the next start goes on", "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.sync = nullptr;
    o.start();
    o.sync->stop();
    REQUIRE(wait_until([&] { return o.turns == 1; }));
    CHECK(o.sync->report().end == End::Interrupted);
    CHECK(o.sync->report().problem.empty());
    CHECK(o.sent().empty());
    o.start();
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
}

TEST_CASE("A sync owed or asked for in a pause is put off until it ends, and none is under way meanwhile",
          "[librarysync]")
{
    Told o;
    o.now = heard(true);
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
    CHECK_FALSE(o.sync->put_off());
    SECTION("owed: the last one ran while more was to come, which is here now")
    {
        o.now = heard(false);
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 2 && !o.sync->busy(); }));
        CHECK_FALSE(o.sync->put_off());
        o.sync->set_paused(true);
        o.now = heard(true);
    }
    SECTION("asked for")
    {
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 2 && !o.sync->busy(); }));
        o.sync->set_paused(true);
        CHECK_FALSE(o.sync->put_off());
        o.sync->sync_now();
    }
    CHECK(o.sync->put_off());
    CHECK_FALSE(o.sync->busy());
    CHECK(o.turns == 2);
    o.sync->set_paused(false);
    CHECK_FALSE(o.sync->put_off());
    CHECK(o.sync->busy());
    REQUIRE(wait_until([&] { return o.turns == 3 && !o.sync->busy(); }));
}

TEST_CASE("What a library waits for is said with who else has it, and since when, over a restart", "[librarysync]")
{
    Told o;
    const Identity laptop{named("laptop", "Laptop")};
    const Identity server{named("server", "Server")};
    o.add_member(laptop);
    o.add_member(server);
    o.now = heard(true);
    // The laptop let its first file go, which no computer connected has.
    o.now.heard.let_go = {{laptop.machine, 1}};
    o.start();
    REQUIRE(wait_until([&] { return o.turns == 1 && !o.sync->busy(); }));
    CHECK(o.sync->report().end == End::Synced);
    CHECK(o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 1}});
    CHECK(o.sync->only_viewer().empty());
    const auto since = o.sync->report().waiting_since;
    REQUIRE(since.isValid());

    SECTION("a restart, and a sync before anyone is connected")
    {
        o.now = seventhslide::link::HeardOf{};
        o.start();
        REQUIRE(wait_until([&] { return o.turns == 2; }));
        CHECK(o.sync->report().end == End::Synced);
        CHECK(o.sync->report().waiting_since.toSecsSinceEpoch() == since.toSecsSinceEpoch());
        o.now = heard(true);
        o.now.heard.let_go = {{laptop.machine, 1}};
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 3 && !o.sync->busy(); }));
        CHECK(o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 1}});
        CHECK(o.sync->report().waiting_since.toSecsSinceEpoch() == since.toSecsSinceEpoch());
        // An edit made while alone leaves it waiting.
        o.now = seventhslide::link::HeardOf{};
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 4; }));
        CHECK(o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 1}});
        // And no longer once nothing is waited for.
        o.now = heard(true);
        o.sync->sync_now();
        REQUIRE(wait_until([&] { return o.turns == 5 && !o.sync->busy(); }));
        CHECK(o.sync->report().waits.empty());
        CHECK_FALSE(o.sync->report().waiting_since.isValid());
        o.start();
        REQUIRE(wait_until([&] { return o.sync->report().opened; }));
        CHECK_FALSE(o.sync->report().waiting_since.isValid());
    }
    SECTION("only a viewer has it")
    {
        const auto run_again = [&] {
            const auto turns = o.turns;
            o.sync->sync_now();
            REQUIRE(wait_until([&] { return o.turns == turns + 1 && !o.sync->busy(); }));
        };
        const auto views_only = [&](const Identity& who, const seventhslide::sync::FileCounts& counts) {
            seventhslide::sync::MemberLog(o.store, o.me, o.uid).set_role(who.machine, Role::Viewer, counts, o.founded.admin);
        };
        views_only(server, {{"church", 1}});
        o.now.heard.has[server.machine] = {{laptop.machine, 1}};
        run_again();
        // The laptop made it, and edits still: it is the one that is waited for.
        CHECK(o.sync->only_viewer().empty());
        o.now.heard.has.erase(server.machine);
        const Identity tablet{named("tablet", "Tablet")};
        o.add_member(tablet);
        views_only(laptop, {{"church", 1}, {laptop.machine, 1}});
        run_again();
        CHECK(o.sync->report().waits == seventhslide::sync::FileCounts{{laptop.machine, 1}});
        // It has what it made itself, connected or not.
        CHECK(o.sync->only_viewer() == "Laptop");
        CHECK_FALSE(o.sync->waits_nearby());
        o.now.heard.has[laptop.machine] = {{laptop.machine, 1}};
        run_again();
        CHECK(o.sync->only_viewer() == "Laptop");
        CHECK(o.sync->waits_nearby());
        // It goes off: known at once, with no sync.
        const auto had = std::exchange(o.now.heard.has, {});
        CHECK_FALSE(o.sync->waits_nearby());
        o.now.heard.has = had;
        // One that edits has it too.
        o.now.heard.has[tablet.machine] = {{laptop.machine, 1}};
        run_again();
        CHECK(o.sync->only_viewer().empty());
    }
}

namespace {

/// ``n`` libraries put online on this computer, each in its own folder, with
/// what ``fill`` puts in; synced by ``LibrarySync``s sharing ``turns``.
struct ManyOnline {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    Identity me{named("church", "Church PC")};
    std::vector<std::filesystem::path> roots;
    std::vector<std::unique_ptr<LibrarySync>> syncs;

    ManyOnline(int n, const std::shared_ptr<seventhslide::link::SyncTurns>& turns,
               const std::function<void(Database&)>& fill)
    {
        for (int i = 0; i < n; ++i) {
            const auto root = dir.path / ("library" + std::to_string(i));
            std::filesystem::create_directories(root);
            auto db = Database::open_file(seventhslide::library::database_file(root));
            seventhslide::db::ensure_schema(db);
            fill(db);
            const auto uid = seventhslide::db::library_uid(db);
            FolderStore store(seventhslide::library::sync_root(root));
            MemberLog(store, me, uid).found(k_passphrase, k_quick);
            auto options = quick();
            options.watch_edits = false;
            options.turns = turns;
            syncs.push_back(std::make_unique<LibrarySync>(root, uid, me, nullptr, options));
            roots.push_back(root);
        }
    }
    bool all_sent()
    {
        return std::ranges::all_of(syncs, [](const auto& s) {
            return !s->busy() && s->store().sequences(Numbered::Changes, "church").size() >= 1;
        });
    }
};

}  // namespace

TEST_CASE("Libraries on one computer sync a few at a time, every one in its turn", "[librarysync][hardening]")
{
    const auto turns = std::make_shared<seventhslide::link::SyncTurns>(2);
    ManyOnline many(5, turns, [](Database& db) { seventhslide::test::fill_library(db); });
    REQUIRE(wait_until([&] { return many.all_sent(); }, 30000));
    CHECK(turns->most_at_once() == 2);
    // One going while it waits for its turn gives it up cleanly.
    many.syncs.front()->sync_now();
    many.syncs.erase(many.syncs.begin());
    for (const auto& s : many.syncs) {
        s->sync_now();
    }
    REQUIRE(wait_until([&] { return many.all_sent(); }, 30000));
    CHECK(turns->most_at_once() == 2);
}

// Hidden: a server's work with many libraries (SEVENTHSLIDE_LIBRARIES,
// default 30; each about 2 MB), two syncing at once, as on a small computer:
// how long until all are sent, and the memory it took.
TEST_CASE("Measure many libraries", "[.pi]")
{
    const char* env = std::getenv("SEVENTHSLIDE_LIBRARIES");
    const int n = env != nullptr ? std::atoi(env) : 30;
    const auto turns = std::make_shared<seventhslide::link::SyncTurns>(2);
    QElapsedTimer timer;
    timer.start();
    ManyOnline many(n, turns, [](Database& db) {
        seventhslide::test::fill_library(db);
        db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 1000) "
                "INSERT INTO songs (id, title, lyrics) SELECT 1000 + i, 'Hymn ' || i, "
                "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
    });
    const auto made_ms = timer.restart();
    REQUIRE(wait_until([&] { return many.all_sent(); }, 600000));
    std::cout << n << " libraries: made in " << made_ms << " ms, all sent in " << timer.elapsed()
              << " ms, at most " << turns->most_at_once() << " at once\n";
}

TEST_CASE("A copy of a synced library made under an earlier machine id of this computer is not held", "[librarysync]")
{
    // This computer goes by another id there now: the old copy, sending as the
    // first still, is refused.
    const FoundedLibrary o;
    seventhslide::library::MachineStore machines(o.dir.path / "node");
    machines.load();
    const auto now = moved_machine_of("church");
    REQUIRE(machines.set_machine_id_in(o.uid, now));
    seventhslide::link::SyncNode node(Identity{"node", "Church PC", o.me.key},
                                      node_options(machines, o.dir.path / "node"));
    CHECK(node.hold(o.uid, o.root) == nullptr);
    CHECK(machines.machine_id_in(o.uid) == now);
}

TEST_CASE("A library whose member list cannot be listed lets no file go, says why, and syncs once it can",
          "[librarysync]")
{
    int readable = 0;
    HeldBack o;
    auto& sync = o.sync;
    auto& store = o.store;
    auto& faults = o.faults;
    o.make_sync();
    QObject::connect(sync.get(), &LibrarySync::listReadable, [&] { ++readable; });
    o.share();
    o.edit_and_snapshot();
    sync->sync_now();
    REQUIRE(wait_until([&] { return !sync->busy(); }));
    REQUIRE(store.sequences(Numbered::Changes, "church").size() == 2);  // the laptop holds them back
    REQUIRE(sync->report().problem.empty());
    // Now it says it holds both: by the list last read, they could go.
    sync->heard_progress(machine_of("laptop"), {{"church", 2}});

    // What lets a file go, or writes in the list, the whole while: none of
    // it happens.
    const auto irreversible = [&] {
        return faults->calls(StoreOp::DropChangesThrough) + faults->calls(StoreOp::RemoveSnapshot)
               + faults->calls(StoreOp::RemovePart) + faults->calls(StoreOp::SetAside)
               + faults->calls(StoreOp::SetAsideSnapshot) + faults->calls(StoreOp::SetAsidePart)
               + faults->calls(StoreOp::Write, "members/");
    };
    const auto members = seventhslide::library::sync_root(o.root) / "members";
    auto unlistable = seventhslide::test::unlistable(*faults, "members/");
    const int before = irreversible();
    sync->sync_now();
    REQUIRE(wait_until([&] { return !sync->report().problem.empty() && !sync->busy(); }));
    CHECK_THAT(sync->report().problem, ContainsSubstring(members.string()));
    CHECK_THAT(sync->report().problem, ContainsSubstring("can't be read"));
    CHECK(faults->fired(unlistable.ids().front()) > 0);
    CHECK(store.dropped_through("church") == 0);
    CHECK(store.sequences(Numbered::Changes, "church").size() == 2);
    CHECK(readable == 0);
    CHECK(irreversible() == before);

    // Tried again by itself, and back: by the list read now, they go.
    unlistable.end();
    REQUIRE(wait_until([&] { return readable == 1 && sync->report().problem.empty() && !sync->busy(); }));
    REQUIRE(wait_until([&] { return store.sequences(Numbered::Changes, "church").empty() && !sync->busy(); }));
    CHECK(store.dropped_through("church") == 2);
    CHECK(faults->calls(StoreOp::Write, "members/") == 0);
    // Read off the library's thread as the turn that let them go ended.
    const auto view = sync->files().view();
    CHECK(view->members.now() != nullptr);
    CHECK(view->dropped.at("church") == 2);
    CHECK(view->changes.at("church")->empty());
}

TEST_CASE("A store option that gives no store is refused as the library is made", "[librarysync]")
{
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    // For the link's store, or for the library thread's.
    const auto none_for = GENERATE(seventhslide::link::StoreRole::Link, seventhslide::link::StoreRole::Library);
    auto options = quick();
    options.store = [none_for](std::shared_ptr<FolderStore> folder,
                               seventhslide::link::StoreRole role) -> std::shared_ptr<seventhslide::sync::SyncStore> {
        if (role == none_for) {
            return nullptr;
        }
        return folder;
    };
    const Identity me{named("church", "Church PC")};
    CHECK_THROWS_AS(LibrarySync(dir.path / "library", std::string(32, 'a'), me, nullptr, options),
                    std::invalid_argument);
}

TEST_CASE("A held library whose member list cannot be read is shown so, and the node's timers go on", "[librarysync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    const auto root = dir.path / "library";
    std::filesystem::create_directories(root);
    std::string uid;
    {
        auto db = Database::open_file(seventhslide::library::database_file(root));
        seventhslide::db::ensure_schema(db);
        uid = seventhslide::db::library_uid(db);
    }
    seventhslide::link::SyncNode node({"laptop", "Laptop", SigningKey::generate()},
                                      node_options(machines, dir.path / "node", true));
    auto* lib = node.hold_new(uid, root);
    REQUIRE(lib != nullptr);
    MemberLog(lib->store(), node.identity(uid), uid).found(k_passphrase, k_quick);
    const auto status_of = [&] {
        const auto status = node.status();
        REQUIRE(status["libraries"].size() == 1);
        return status["libraries"][0];
    };
    REQUIRE(wait_until([&] { return status_of()["standing"] == "member"; }));

    // An entry of another computer's that no read gets: a folder in its place.
    const auto entry = seventhslide::test::unread_entry(seventhslide::library::sync_root(root) / "members");
    std::filesystem::create_directories(entry);
    CHECK_NOTHROW((void)node.status());
    CHECK_NOTHROW(node.reach().check());
    CHECK_NOTHROW(node.sync_now());
    // Once the library's own sync read it.
    REQUIRE(wait_until([&] { return status_of()["standing"] == "unreadable"; }));
    const auto now = status_of();
    CHECK_THAT(now["problem"].get<std::string>(), ContainsSubstring(entry.string()));
    CHECK(now["founded"] == true);  // as last read
    // The library's own sync finds it too; a throw on the way out of a timer
    // would end the test here.
    REQUIRE(wait_until([&] { return lib->report().problem == now["problem"].get<std::string>(); }));

    std::filesystem::remove_all(entry.parent_path());
    REQUIRE(wait_until([&] { return status_of()["standing"] == "member" && lib->report().problem.empty(); }));
}

TEST_CASE("A computer let go of while a library's member list could not be read is reached again once it can",
          "[librarysync]")
{
    Computer church("church", "Church PC");
    const auto founded = put_online(church);

    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    auto options = node_options(machines, dir.path / "node", true);
    options.reach_options.check_ms = 100;
    options.reach_options.lan_grace_ms = 0;
    // Longer than the test: an address that failed is tried again only when
    // asked to.
    options.reach_options.first_retry_ms = 600000;
    options.reach_options.longest_retry_ms = 600000;
    // The node's stores of the library, through the link and its thread.
    const auto faults = std::make_shared<FaultPlan>();
    options.library.store = seventhslide::test::faulty(faults);
    std::filesystem::create_directories(options.data);
    seventhslide::link::SyncNode node(Identity{"laptop", "Laptop", SigningKey::generate()}, options);
    const auto release = qScopeGuard([&] { faults->clear(); });
    const auto invite =
        seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin));
    auto* joining = node.hold_joining(invite.invite, dir.path / "laptop");
    REQUIRE(joining != nullptr);
    auto& lib = *joining;
    MemberLog(lib.store(), node.identity(church.uid), church.uid).join(invite);
    const auto read = seventhslide::sync::member_list(lib.store(), church.uid);
    REQUIRE(read.now() != nullptr);
    const auto own = seventhslide::sync::own_invite(*read.now(), lib.machine());
    REQUIRE(own.has_value());
    node.reach().set_typed_addresses(church.key().fingerprint(), {"127.0.0.1:" + std::to_string(church.port())});
    node.link().connect_to(QStringLiteral("127.0.0.1"), church.port(), church.key(), {{church.uid, own->entry}});
    const auto shared = [&] {
        const auto* peer = node.link().peer_with(church.key());
        return peer != nullptr && peer->ready() && peer->libraries().contains(church.uid);
    };
    REQUIRE(wait_until([&] { return lib.report().arrived && lib.report().problem.empty() && shared(); },
                       scaled(30000)));

    auto members = seventhslide::test::unlistable(*faults, "members/");
    lib.sync_now();
    REQUIRE(wait_until([&] { return !lib.report().problem.empty(); }));
    // The connection goes, and the one made again shares nothing, so it
    // closes too: that address waits longer than the test to be tried.
    int unshared = 0;
    const QObject watching;
    QObject::connect(&node.link(), &seventhslide::link::Link::peer_closed, &watching,
                     [&](seventhslide::link::Peer* peer, const QString&) { unshared += peer->ready() ? 0 : 1; });
    for (auto* peer : church.link.peers()) {
        peer->close(QStringLiteral("Gone a moment"));
    }
    REQUIRE(wait_until([&] { return unshared > 0 && node.link().peer_with(church.key()) == nullptr; }));

    members.end();
    REQUIRE(wait_until([&] { return lib.report().problem.empty() && shared(); }, scaled(30000)));
}

TEST_CASE("Work run on a library's thread is in the library's view before it is said to be done", "[librarysync]")
{
    Online online;
    std::optional<std::string> named;
    online.sync->run(
        [uid = online.uid](seventhslide::sync::SyncStore& store, const Identity& me) {
            MemberLog(store, me, uid).rename("Church office");
            return nlohmann::json{{"ok", true}, {"wrote", true}};
        },
        [&](const nlohmann::json&) {
            named = online.sync->files().view()->members_now().find("church")->name;
        });
    REQUIRE(wait_until([&] { return named.has_value(); }));
    CHECK(*named == "Church office");
}
