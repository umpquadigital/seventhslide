// One synced library on its own thread (library_sync.hpp): an edit made in
// the window sent a moment after it settles, a pause, and changes from
// another computer reported by table.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/link/sync_turns.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/sync/snapshot.hpp>
#include <seventhslide/sync/sync_engine.hpp>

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
#include <stdexcept>
#include <string>
#include <utility>

using Catch::Matchers::ContainsSubstring;
using seventhslide::link::LibrarySync;
using namespace seventhslide::test::link_fixture;
using seventhslide::test::Fault;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultStore;
using seventhslide::test::moved_machine_of;
using seventhslide::test::moving;
using seventhslide::test::StoreOp;
using seventhslide::test::wait_until;

namespace {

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
    Online() { sync->share_everything(); }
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
        options.prune_every_ms = 0;
        options.store = seventhslide::test::faulty(faults);
        sync = std::make_unique<LibrarySync>(root, uid, me, nullptr, options);
    }
    /// Its first change file is sent.
    void share()
    {
        sync->share_everything();
        REQUIRE(wait_until([&] { return sent().size() == 1 && !sync->busy(); }));
    }
    /// A second is, and a snapshot holds both (written here as any computer
    /// due one would).
    void edit_and_snapshot()
    {
        window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
        REQUIRE(wait_until([&] { return sent().size() == 2 && !sync->busy(); }));
        SyncEngine(window, store, root / "media", me).snapshot();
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

/// All of ``church``'s files of ``kinds``, and its admin keys, put in ``to``,
/// which has none of them yet: what the link brings a computer joining.
/// ``copy_files`` takes one kind, and only the files ``to`` lacks.
void bring_files(Computer& church, seventhslide::sync::SyncStore& to, std::initializer_list<Numbered> kinds)
{
    for (const auto kind : kinds) {
        for (const auto& machine : church.store.machines(kind)) {
            for (const auto n : church.store.sequences(kind, machine)) {
                to.write(kind, machine, n, church.store.read(kind, machine, n));
            }
        }
    }
    for (const auto& fp : church.store.admin_keys()) {
        to.write_admin_key(fp, church.store.read_admin_key(fp));
    }
}

}  // namespace

TEST_CASE("A library put online sends everything, then each edit made in the window", "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    CHECK(o.sync->report().joined);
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
    sync.share_everything();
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

TEST_CASE("A record too large to sync is said once, is not left to send, and goes from the report once fixed",
          "[librarysync]")
{
    Online o;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !o.sync->busy(); }));
    const LoggedWarnings logged;
    // Some 13 MB of lyrics: past the largest record.
    o.window.exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', "
                  "'[V1]\n' || substr(hex(randomblob(6600000)), 1, 13000000))");
    REQUIRE(wait_until([&] { return o.sync->report().too_large.size() == 1 && !o.sync->busy(); }));
    CHECK(o.sync->report().too_large.front().title == "Psalm 119");
    // Marked still, but nothing it can send.
    CHECK_FALSE(o.sync->report().unsent);

    // Another edit is sent; the record is not said again.
    o.window.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(wait_until([&] { return o.sent().size() == 2 && !o.sync->busy(); }));
    CHECK(o.sync->report().too_large.size() == 1);
    INFO(logged.all());
    CHECK(logged.count({"too large to sync", "Psalm 119"}) == 1);

    // Made smaller, it goes, and so does what the report says of it.
    o.window.exec("UPDATE songs SET lyrics = '[V1]\nGreat peace' WHERE title = 'Psalm 119'");
    REQUIRE(wait_until([&] { return o.sent().size() == 3 && !o.sync->busy(); }));
    CHECK(o.sync->report().too_large.empty());
    CHECK(logged.count({"too large to sync", "Psalm 119"}) == 1);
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
    seventhslide::db::SyncBookkeeping(o.window).clear_marks();
    auto options = quick();
    options.watch_edits = false;
    auto sync = std::make_unique<LibrarySync>(o.root, o.uid, o.me, nullptr, options);
    sync->set_paused(true);
    wait_for_library_thread(*sync);
    DamagedTable outbox(o.window, "sync_outbox");
    sync->share_everything();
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
                             "(SELECT record_key FROM sync_shared WHERE record_table = 'songs')",
                             -1)
          == 0);
}

TEST_CASE("Changes from another computer are applied, and said by record", "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(church.sync().changes_sent == 1);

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
    for (const auto kind : {Numbered::Members, Numbered::Changes}) {
        for (const auto& machine : church.store.machines(kind)) {
            for (const auto n : church.store.sequences(kind, machine)) {
                sync->store().write(kind, machine, n, church.store.read(kind, machine, n));
            }
        }
    }
    for (const auto& fp : church.store.admin_keys()) {
        sync->store().write_admin_key(fp, church.store.read_admin_key(fp));
    }
    sync->schedule_sync();
    REQUIRE(wait_until([&] { return sync->report().joined && !changed.empty(); }));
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
    auto sync = std::make_unique<LibrarySync>(dir.path / "laptop", church.uid, laptop, [] { return true; }, options);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_files(church, sync->store(), {Numbered::Members, Numbered::Changes});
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
            REQUIRE_FALSE(sync->report().joined);
        }
        // Then nothing: it joins once the wait is up.
        REQUIRE(wait_until([&] { return sync->report().joined; }));
        CHECK(timer.elapsed() >= last + options.join_wait_ms);
    }
    SECTION("nothing coming")
    {
        REQUIRE(wait_until([&] { return sync->report().joined; }));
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
    auto sync = std::make_unique<LibrarySync>(root, church.uid, laptop, [busy] { return busy->load(); }, options);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    bring_files(church, sync->store(), {Numbered::Members, Numbered::Changes});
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
    CHECK_FALSE(sync->report().joined);
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_machines") == 0);
    CHECK(count_in(root, "SELECT COUNT(*) FROM signage_sends") == 0);

    // The files have come: it joins, and the library has arrived.
    busy->store(false);
    sync->schedule_sync();
    REQUIRE(wait_until([&] {
        const auto report = sync->report();
        return report.joined || !report.problem.empty();
    }));
    CHECK(sync->report().problem.empty());
    REQUIRE(sync->report().joined);
    CHECK(sync->report().arrived);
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
    bring_files(church, sync->store(), {Numbered::Members});
    sync->schedule_sync();
    REQUIRE(wait_until([&] {
        const auto report = sync->report();
        return report.joined || !report.problem.empty();
    }));
    REQUIRE(sync->report().joined);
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
            for (const auto& m : from->machines(Numbered::Members)) {
                const auto there = to->sequences(Numbered::Members, m);
                for (const auto n : from->sequences(Numbered::Members, m)) {
                    if (std::ranges::find(there, n) == there.end()) {
                        to->write(Numbered::Members, m, n, from->read(Numbered::Members, m, n));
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
    SECTION("on the list under its first key, amid a move to a new id")
    {
        trade_lists();
        REQUIRE(machines.start_move_in(uid, machine, seventhslide::library::new_machine_id()));
        CHECK(node.hold(uid, root) == nullptr);
        CHECK(node.not_held(uid) == seventhslide::link::SyncNode::NotHeld::AnotherKey);
        // The move is as it was: given up once the key is back.
        CHECK(machines.moving_from(uid) == machine);
        seventhslide::link::SyncNode again(before, options);
        auto* held = again.hold(uid, root);
        REQUIRE(held != nullptr);
        CHECK(held->machine() == machine);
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
    const auto entry = seventhslide::library::sync_root(dir.path / broken) / "members" / std::string(32, 'c')
                       / "0000000001.json";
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
    REQUIRE(church.engine.snapshot());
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
                    return have_all() || looked > looked_before || report.joined || !report.problem.empty();
                },
                deadline.left()));
        }
        const auto report = lib.report();
        if (!early && (report.joined || !report.problem.empty())) {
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
    // Then it joins from the snapshot: no change file is replayed.
    REQUIRE(wait_until([&] { return lib.report().joined; }, deadline.left()));
    CHECK(lib.report().problem.empty());
    CHECK(lib.report().files_applied == 0);
}

TEST_CASE("Old files go once every member has said it has them, and what each said is kept; old snapshots go",
          "[librarysync][housekeeping]")
{
    HeldBack o;
    auto& sync = o.sync;
    auto& store = o.store;
    auto& faults = o.faults;

    // Snapshots of the format before parts, which nothing reads.
    const auto old_snapshots = seventhslide::library::sync_root(o.root) / "snapshots";
    std::filesystem::create_directories(old_snapshots / "church");
    std::ofstream(old_snapshots / "church" / "0000000002.json") << "{}";

    o.make_sync();
    o.share();
    // They go, once.
    CHECK_FALSE(std::filesystem::exists(old_snapshots));
    CHECK_FALSE(store.remove_old_snapshots());
    o.edit_and_snapshot();

    // The laptop, never heard from, holds them.
    sync->sync_now();
    REQUIRE(wait_until([&] { return !sync->busy(); }));
    CHECK(store.sequences(Numbered::Changes, "church").size() == 2);
    std::atomic<int> told = 0;
    QObject::connect(sync.get(), &LibrarySync::synced, sync.get(),
                     [&](int, bool, const QString& problem) { told += problem.isEmpty() ? 0 : 1; });
    sync->heard_progress(machine_of("laptop"), {{"church", 2}});
    // It says it has them, but what went cannot be noted (its folder takes no
    // new file): said as it stands, and logged here alone, not by whoever
    // logs what a sync did.
    {
        const auto no_new_file = faults->scoped(
            {.ops = {StoreOp::DropChangesThrough}, .under = "changes/church/", .fault = Fault::WriteFails});
        sync->sync_now();
        REQUIRE(wait_until([&] { return !sync->report().problem.empty() && !sync->busy(); }));
        CHECK(sync->report().problem.starts_with("Old sync files could not be let go of. A sync folder could not note"));
        CHECK(told == 0);
        CHECK(faults->fired(no_new_file.ids().front()) > 0);
        CHECK(store.sequences(Numbered::Changes, "church").size() == 2);
    }
    // It can: they go.
    sync->sync_now();
    REQUIRE(wait_until([&] { return store.sequences(Numbered::Changes, "church").empty(); }));
    CHECK(store.dropped_through("church") == 2);
    CHECK(sync->applied_files()->at("church") == 2);

    // What it said is kept, for after a restart.
    sync.reset();
    const auto kept = nlohmann::json::parse(std::ifstream(seventhslide::library::sync_root(o.root) / "progress.json"));
    CHECK(kept[machine_of("laptop")]["applied"]["church"] == 2);
}

namespace {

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

/// ``who``, with all ``store`` has, makes each of ``edits`` and sends it to
/// ``store``: a change file for each is put there.
void send_edits(FolderStore& store, const std::string& uid, const Identity& who,
                const std::vector<std::string>& edits)
{
    seventhslide::test::TempDir there;
    FolderStore theirs(there.path / "sync");
    copy_files(store, theirs, Numbered::Members);
    copy_files(store, theirs, Numbered::Changes);
    auto db = new_library();
    SyncEngine engine(db, theirs, there.path / "media", who);
    engine.join(uid);
    REQUIRE(engine.sync().files_applied > 0);
    for (const auto& edit : edits) {
        db.exec(edit);
        REQUIRE(engine.sync().changes_sent == 1);
    }
    copy_files(theirs, store, Numbered::Changes);
}
void send_edit(FolderStore& store, const std::string& uid, const Identity& who, const std::string& edit)
{
    send_edits(store, uid, who, {edit});
}

/// A join entry for ``who`` on an invite with no proof, as SeventhSlide made
/// them before an invite had to prove itself: today's rules refuse it.
std::string unproved_join(const Identity& who, const std::string& library, const SigningKey& admin,
                          const std::map<std::string, std::int64_t>& seen)
{
    seventhslide::sync::Invite bare;
    bare.library = library;
    bare.role = Role::Editor;
    bare.expires = k_expires;
    bare.id = "0123456701234567";
    bare.seen = seen;
    auto invite = bare.to_json();
    invite.erase("proof");
    const auto one_time = SigningKey::generate();
    const nlohmann::json body{
        {"format", seventhslide::sync::k_member_format},
        {"library", library},
        {"machine", who.machine},
        {"sequence", 1},
        {"seen", seen},
        {"time", "2026-11-02T00:15:44Z"},
        {"kind", "join"},
        {"computer",
         {{"machine", who.machine}, {"key", who.key.public_key().base64()}, {"name", who.computer}}},
        {"invite", seventhslide::sync::seal(invite, {{seventhslide::sync::k_signed_as_admin, &admin}})}};
    return seventhslide::sync::seal(body, {{seventhslide::sync::k_signed_as_computer, &who.key},
                                           {seventhslide::sync::k_signed_as_invite, &one_time}});
}

}  // namespace

TEST_CASE("A snapshot that came while the link was busy is caught up from once the link has nothing more on its way",
          "[librarysync]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::test::TempDir dir;
    Identity laptop{named("laptop", "Laptop")};
    bool busy = false;
    auto options = quick();
    options.watch_edits = false;  // nothing else asks for a sync
    auto sync = std::make_unique<LibrarySync>(dir.path / "laptop", church.uid, laptop, [&busy] { return busy; }, options);
    int turns = 0;
    QObject::connect(sync.get(), &LibrarySync::turn_ended, [&turns] { ++turns; });
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    MemberLog(sync->store(), laptop, church.uid).join(seventhslide::sync::read_invite(code));
    // Joined with the member list alone.
    bring_files(church, sync->store(), {Numbered::Members});
    sync->sync_now();
    REQUIRE(wait_until([&] { return sync->report().joined && !sync->busy(); }));
    REQUIRE_FALSE(sync->report().arrived);

    // A snapshot comes, and the church's change files do not: only the
    // snapshot is brought. The link has something else on its way as the
    // library syncs.
    REQUIRE(church.engine.snapshot());
    for (const auto& part : church.store.parts()) {
        sync->store().write_part(part.sha256, church.store.read_part(part.sha256));
    }
    for (const auto& name : church.store.snapshots()) {
        sync->store().write_snapshot(name, church.store.read_snapshot(name));
    }
    busy = true;
    turns = 0;
    sync->sync_now();
    REQUIRE(wait_until([&] { return turns == 1; }));
    CHECK_FALSE(sync->report().arrived);

    SECTION("the link is done")
    {
        busy = false;
        CHECK(sync->busy());  // not in step yet
        REQUIRE(wait_until([&] { return !sync->busy(); }));
        CHECK(turns == 2);
    }
    SECTION("synced again while the link is still busy, it still catches up once the link is done")
    {
        sync->sync_now();
        REQUIRE(wait_until([&] { return turns == 2; }));
        CHECK_FALSE(sync->report().arrived);
        busy = false;
        REQUIRE(wait_until([&] { return !sync->busy(); }));
        CHECK(turns == 3);
    }
    SECTION("paused as the link is done, it goes on after the pause")
    {
        sync->set_paused(true);
        busy = false;
        REQUIRE(wait_until([&] { return !sync->busy(); }));
        CHECK(turns == 1);
        sync->set_paused(false);
        REQUIRE(wait_until([&] { return !sync->busy(); }));
    }
    CHECK(sync->report().problem.empty());
    CHECK(sync->report().arrived);
    CHECK(sync->applied_files()->at("church") == 1);
}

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
    REQUIRE(wait_until([&] { return o.sync->applied_files()->contains(pew.machine) && !o.sync->busy(); }));
    CHECK(o.sync->applied_files()->at(pew.machine) == 1);
    CHECK(count_in(o.root, "SELECT COUNT(*) FROM songs WHERE key = 'A'") == 1);
}

TEST_CASE("A computer whose join today's rules refuse holds up no one: its files go in a snapshot "
          "at once, and a computer waiting on them says so",
          "[librarysync]")
{
    Online o;
    auto& church = o.sync;
    auto& window = o.window;
    auto& store = o.store;
    const auto& uid = o.uid;
    REQUIRE(wait_until([&] { return o.sent().size() == 1 && !church->busy(); }));

    // "fedora" joined before an invite had to prove itself, and the church
    // took in what it wrote. Its join counts no longer.
    // ``who``, with all the church has, makes ``edit`` and sends it to the church.
    const auto send_from = [&](const Identity& who, const std::string& edit) { send_edit(store, uid, who, edit); };
    Identity fedora{named("fedora", "Fedora")};
    store.write(Numbered::Members, machine_of("fedora"), 1,
                unproved_join(fedora, uid, o.founded.admin,
                              seventhslide::sync::read_members(store, uid).heads));
    REQUIRE(seventhslide::sync::read_members(store, uid).find(machine_of("fedora")) == nullptr);
    send_from(fedora, "UPDATE songs SET key = 'F' WHERE title = 'Amazing Grace'");
    CHECK(church->store().snapshots().empty());
    church->sync_now();
    // Taken in here, it goes in a snapshot straight away: the others refuse it.
    REQUIRE(wait_until([&] { return !church->store().snapshots().empty() && !church->busy(); }));
    CHECK(church->applied_files()->at(machine_of("fedora")) == 1);
    CHECK(window.query_int("SELECT COUNT(*) FROM songs WHERE key = 'F'", -1) == 1);
    const auto snapshots = church->store().snapshots();
    REQUIRE(snapshots.size() == 1);
    const auto label = seventhslide::test::read_index(church->store(), snapshots.front());
    CHECK(label.files.at(machine_of("fedora")) == 1);
    // Once is enough.
    church->sync_now();
    REQUIRE(wait_until([&] { return !church->busy(); }));
    CHECK(church->store().snapshots() == snapshots);
    window.exec("UPDATE songs SET title = 'It Is Well With My Soul' WHERE id = 2");
    REQUIRE(wait_until([&] { return o.sent().size() == 2 && !church->busy(); }));
    // A member's file, which the church builds on too.
    Identity pew{named("pew", "Pew PC")};
    o.add_member(pew);
    send_from(pew, "UPDATE songs SET lyrics = '[V1]\nfrom the pew' WHERE title = 'Amazing Grace'");
    church->sync_now();
    REQUIRE(wait_until([&] { return church->applied_files()->contains(machine_of("pew")) && !church->busy(); }));
    window.exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return o.sent().size() == 3 && !church->busy(); }));
    CHECK(church->store().snapshots() == snapshots);  // the one it wrote holds the fedora's

    // A laptop joining gets every file but the fedora's, which its gate
    // refuses, and the pew's, not come yet; and no snapshot yet: the church's
    // second file waits.
    const auto laptop_root = o.dir.path / "laptop";
    Identity laptop{named("laptop", "Laptop")};
    bool busy = false;
    auto joiner = std::make_unique<LibrarySync>(laptop_root, uid, laptop, [&busy] { return busy; }, quick());
    int turns = 0;
    QObject::connect(joiner.get(), &LibrarySync::turn_ended, [&turns] { ++turns; });
    MemberLog(joiner->store(), laptop, uid).join(seventhslide::sync::read_invite(o.invite()));
    copy_files(store, joiner->store(), Numbered::Members);
    joiner->sync_now();
    REQUIRE(wait_until([&] { return joiner->report().joined && !joiner->busy(); }));
    for (const auto n : store.sequences(Numbered::Changes, "church")) {
        joiner->store().write(Numbered::Changes, "church", n, store.read(Numbered::Changes, "church", n));
    }
    // Not said while the link has more on its way, which may be what it waits
    // for; then without being asked again.
    busy = true;
    turns = 0;
    joiner->sync_now();
    REQUIRE(wait_until([&] { return turns == 1; }));
    CHECK(joiner->report().waiting_on.empty());
    busy = false;
    REQUIRE(wait_until([&] { return !joiner->report().waiting_on.empty() && !joiner->busy(); }));
    const auto waiting = joiner->report().waiting_on;
    REQUIRE(waiting.size() == 1);
    CHECK(waiting.front().machine == machine_of("fedora"));
    CHECK(waiting.front().name == "Fedora");
    CHECK(joiner->applied_files()->at("church") == 1);

    // The snapshot comes, its parts first: it catches up from it, and has all
    // the church has.
    for (const auto& part : church->store().parts()) {
        joiner->store().write_part(part.sha256, church->store().read_part(part.sha256));
    }
    for (const auto& name : church->store().snapshots()) {
        joiner->store().write_snapshot(name, church->store().read_snapshot(name));
    }
    // Heard from the church, which says it has what its snapshot holds.
    joiner->heard_progress("church", church->applied_files().value_or(std::map<std::string, std::int64_t>{}));
    joiner->sync_now();
    REQUIRE(wait_until([&] { return joiner->applied_files()->contains(machine_of("fedora")) && !joiner->busy(); }));
    CHECK(joiner->applied_files()->at("church") == 2);
    CHECK(joiner->applied_files()->at(machine_of("fedora")) == 1);
    // The church's third file waits for the pew's, which this computer would
    // take in once it comes: nothing to say.
    CHECK(joiner->report().waiting_on.empty());

    copy_files(store, joiner->store(), Numbered::Changes, machine_of("fedora"));
    joiner->sync_now();
    REQUIRE(wait_until([&] { return joiner->applied_files()->contains(machine_of("pew")) && !joiner->busy(); }));
    CHECK(joiner->applied_files()->at("church") == 3);
    CHECK(joiner->report().waiting_on.empty());
    joiner.reset();
    church.reset();
    auto copy = Database::open_file(seventhslide::library::database_file(laptop_root));
    seventhslide::test::check_same_records(copy, window);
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
            syncs.back()->share_everything();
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

namespace {

/// Every file ``from``'s store has that ``to``'s lacks, as the link brings
/// them: member list entries, change files not let go of there, snapshots
/// (their parts first).
void bring(FolderStore& from, FolderStore& to)
{
    copy_files(from, to, Numbered::Members);
    for (const auto& machine : from.machines(Numbered::Changes)) {
        const auto have = to.sequences(Numbered::Changes, machine);
        for (const auto n : from.sequences(Numbered::Changes, machine)) {
            if (n > to.dropped_through(machine) && std::ranges::find(have, n) == have.end()) {
                to.write(Numbered::Changes, machine, n, from.read(Numbered::Changes, machine, n));
            }
        }
    }
    const auto there = to.snapshots();
    for (const auto& name : from.snapshots()) {
        if (std::ranges::find(there, name) != there.end()) {
            continue;
        }
        for (const auto& part : seventhslide::test::read_index(from, name).parts) {
            to.write_part(part.sha256, from.read_part(part.sha256));
        }
        to.write_snapshot(name, from.read_snapshot(name));
    }
}

/// A library in a folder, its engine as ``me``.
struct Folder {
    std::filesystem::path root;
    FolderStore store;
    Identity me;
    Database db;
    SyncEngine engine;

    Folder(const std::filesystem::path& at, Identity who)
        : root(at), store(seventhslide::library::sync_root(at)), me(std::move(who)),
          db((std::filesystem::create_directories(at), Database::open_file(seventhslide::library::database_file(at)))),
          engine((seventhslide::db::ensure_schema(db), db), store, seventhslide::library::media_root(at), me)
    {
    }
    std::int64_t count(const std::string& sql) { return db.query_int64(sql, -1); }
    /// Add a song titled ``title``, and send it.
    void add_song(const std::string& title)
    {
        db.exec("INSERT INTO songs (title, lyrics) VALUES ('" + title + "', '[V1]\nline')");
        REQUIRE(engine.sync().changes_sent > 0);
    }
    /// Write a snapshot, then let go of what it holds as housekeeping does
    /// with every other member away for long.
    void snapshot_and_let_go(const std::string& uid)
    {
        REQUIRE(engine.snapshot());
        const auto members = seventhslide::sync::read_members(store, uid);
        std::map<std::string, seventhslide::sync::Progress> heard;
        for (const auto& [machine, m] : members.members) {
            heard[machine] = {{}, "2026-01-01T00:00:00Z"};
        }
        seventhslide::sync::let_go(store, seventhslide::sync::old_files(store, members, me.machine,
                                                                        seventhslide::db::SyncBookkeeping(db).applied(),
                                                                        seventhslide::db::SyncBookkeeping(db).counter(),
                                                                        heard, "2099-01-01T00:00:00Z"));
    }
};

}  // namespace

namespace {

/// A laptop apart from the church: the church put a library online, the
/// laptop joined it, then each changed it apart for long and let go of its
/// files, the church more; the church's snapshot has reached the laptop. The
/// laptop's sync node, not holding it yet.
struct ApartLaptop {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    Folder church{dir.path / "church", named("church", "Church PC")};
    std::string uid;
    Folder laptop{dir.path / "laptop", named("laptop", "Laptop")};
    seventhslide::library::MachineStore machines{dir.path / "node"};
    std::unique_ptr<seventhslide::link::SyncNode> node;
    /// How often the node said the library is apart.
    int apart = 0;
    /// Run as a refresh has written the move (``LibrarySync::Options::after_move``).
    std::function<void()> after_move;

    ApartLaptop()
    {
        seventhslide::test::fill_library(church.db);
        uid = seventhslide::db::library_uid(church.db);
        const auto founded = MemberLog(church.store, church.me, uid).found(k_passphrase, k_quick);
        church.engine.share_everything();
        REQUIRE(church.engine.sync().changes_sent > 0);
        MemberLog(laptop.store, laptop.me, uid)
            .join(seventhslide::sync::read_invite(
                MemberLog(church.store, church.me, uid).invite(Role::Editor, k_expires, founded.admin)));
        bring(laptop.store, church.store);
        bring(church.store, laptop.store);
        laptop.engine.join(uid);
        REQUIRE(laptop.engine.sync().files_applied == 1);

        church.add_song("Church 0");
        church.add_song("Church 1");
        church.snapshot_and_let_go(uid);
        laptop.add_song("Laptop 0");
        laptop.snapshot_and_let_go(uid);
        // A media file of the laptop's own, which only a copy keeps.
        std::filesystem::create_directories(laptop.root / "media" / "images");
        std::ofstream(laptop.root / "media" / "images" / "aa11.png", std::ios::binary) << "the laptop's";
        bring(church.store, laptop.store);
        // The church said over a connection what it applied.
        std::ofstream(seventhslide::library::sync_root(laptop.root) / "progress.json")
            << nlohmann::json{{"church",
                               {{"applied", seventhslide::db::SyncBookkeeping(church.db).applied()},
                                {"at", seventhslide::sync::now_utc()}}}}
                   .dump();

        machines.load();
        REQUIRE(machines.set_machine_id_in(uid, machine_of("laptop")));
        auto options = node_options(machines, dir.path / "node");
        options.library.after_move = [this] {
            if (after_move) {
                after_move();
            }
        };
        node = std::make_unique<seventhslide::link::SyncNode>(Identity{"node", "Laptop", laptop.me.key}, options);
        QObject::connect(node.get(), &seventhslide::link::SyncNode::apart, [this](const std::string&) { ++apart; });
    }

    /// Held, the library syncs once, and says it is apart.
    LibrarySync* held_apart()
    {
        apart = 0;
        auto* held = node->hold(uid, laptop.root);
        REQUIRE(held != nullptr);
        REQUIRE(wait_until([&] { return apart > 0 && !held->busy(); }));
        CHECK(held->report().apart);
        return held;
    }
    /// Taken as the church has it, a copy kept at ``copy`` when given.
    seventhslide::link::SyncNode::Refreshed refresh(const std::optional<std::filesystem::path>& copy)
    {
        std::optional<seventhslide::link::SyncNode::Refreshed> done;
        node->refresh(uid, copy, [&](const seventhslide::link::SyncNode::Refreshed& out) { done = out; });
        REQUIRE(wait_until([&] { return done.has_value(); }));
        return *done;
    }
    /// The laptop is as the church has it, under machine id ``moved``, and
    /// syncs.
    void check_taken(const std::string& moved)
    {
        auto* held = node->library(uid);
        REQUIRE(held != nullptr);
        CHECK(held->machine() == moved);
        CHECK(machines.machine_id_in(uid) == moved);
        REQUIRE(wait_until([&] { return held->report().joined && !held->busy(); }));
        CHECK_FALSE(held->report().apart);
        CHECK(held->applied_files());
        CHECK(laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Church 1'") == 1);
        CHECK(laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 0);
        const auto list = seventhslide::sync::read_members(held->store(), uid);
        CHECK(list.find(machine_of("laptop"))->removed);
        REQUIRE(list.find(moved) != nullptr);
        CHECK_FALSE(list.find(moved)->removed);
    }
};

}  // namespace

TEST_CASE("A library apart from the others syncs nothing, and is taken as they have it under a new machine id, "
          "a copy of it as it was kept first",
          "[librarysync][apart]")
{
    ApartLaptop a;
    // Apart: it applies and sends nothing, and says nothing of what it has
    // applied, after a restart as before.
    for (int start = 0; start < 2; ++start) {
        auto* held = a.held_apart();
        CHECK_FALSE(held->applied_files());
        CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Church 0'") == 0);
        CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 1);
        a.node->let_go(a.uid);
    }

    // Copied first, then taken as the church has it.
    a.held_apart();
    const auto copy = a.dir.path / "copy";
    const auto done = a.refresh(copy);
    CHECK(done.problem.empty());
    CHECK(done.copied);
    CHECK(done.held_again);
    const auto moved = a.machines.machine_id_in(a.uid);
    REQUIRE(moved);
    CHECK(*moved != machine_of("laptop"));
    a.check_taken(*moved);

    // The copy: the library as the laptop had it, a library of its own, its
    // media linked, and nothing left of it being made.
    auto kept = Database::open_file(seventhslide::library::database_file(copy));
    CHECK(kept.query_int64("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'", -1) == 1);
    CHECK(kept.query_int64("SELECT COUNT(*) FROM songs WHERE title = 'Church 0'", -1) == 0);
    CHECK(seventhslide::db::library_uid(kept) != a.uid);
    CHECK(seventhslide::db::SyncBookkeeping(kept).applied().empty());
    CHECK_FALSE(seventhslide::db::SyncBookkeeping(kept).sender());
    CHECK_FALSE(std::filesystem::exists(seventhslide::library::sync_root(copy)));
    CHECK(std::filesystem::equivalent(copy / "media" / "images" / "aa11.png",
                                      a.laptop.root / "media" / "images" / "aa11.png"));
    CHECK_FALSE(std::filesystem::exists(a.dir.path / "copy.copying"));
}

TEST_CASE("A library that cannot be copied first is not taken: it stays as it was, under the id it had, apart",
          "[librarysync][apart]")
{
    ApartLaptop a;
    a.held_apart();
    // Something is where the copy would go.
    std::ofstream(a.dir.path / "copy") << "in the way";
    const auto done = a.refresh(a.dir.path / "copy");
    CHECK_FALSE(done.problem.empty());
    CHECK_FALSE(done.copied);
    CHECK_FALSE(done.held_again);
    CHECK(a.machines.machine_id_in(a.uid) == machine_of("laptop"));
    auto* held = a.node->library(a.uid);
    REQUIRE(held != nullptr);
    CHECK(held->machine() == machine_of("laptop"));
    a.apart = 0;
    held->sync_now();
    REQUIRE(wait_until([&] { return a.apart > 0 && !held->busy(); }));
    CHECK(held->report().apart);
    CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 1);
    CHECK_FALSE(std::filesystem::exists(a.dir.path / "copy.copying"));
}

TEST_CASE("A move to a new machine id cut short is taken up again where it stopped", "[librarysync][apart]")
{
    ApartLaptop a;
    std::string moved;
    SECTION("its new id kept, and no entry written under it")
    {
        // The move given up: held as the id it still sends under, kept
        // again; apart still.
        REQUIRE(a.machines.start_move_in(a.uid, machine_of("laptop"), moved_machine_of("laptop")));
        auto* held = a.held_apart();
        CHECK(held->machine() == machine_of("laptop"));
        CHECK(a.machines.machine_id_in(a.uid) == machine_of("laptop"));
        CHECK_FALSE(a.machines.moving_from(a.uid));
        const auto done = a.refresh(std::nullopt);
        CHECK(done.problem.empty());
        moved = a.machines.machine_id_in(a.uid).value_or("");
        CHECK(moved != machine_of("laptop"));
    }
    SECTION("moved, and the library not taken")
    {
        // Held as the new id, the library sending as the old one: apart, and
        // taken as that id, with no move again.
        MemberLog(a.laptop.store, moving(a.laptop.me), a.uid).move(machine_of("laptop"), 0);
        REQUIRE(a.machines.start_move_in(a.uid, machine_of("laptop"), moved_machine_of("laptop")));
        auto* held = a.held_apart();
        CHECK(held->machine() == moved_machine_of("laptop"));
        CHECK_FALSE(a.machines.moving_from(a.uid));
        CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 1);
        const auto done = a.refresh(std::nullopt);
        CHECK(done.problem.empty());
        moved = moved_machine_of("laptop");
        CHECK(a.laptop.store.sequences(Numbered::Members, moved_machine_of("laptop")).size() == 1);
    }
    a.check_taken(moved);
}

TEST_CASE("A library whose move was written, and whose taking failed after it, is held under the id it moved to, "
          "apart and on the list, and is taken later with no move again",
          "[librarysync][apart]")
{
    ApartLaptop a;
    a.after_move = [] { throw std::runtime_error("Cut short after the move"); };
    a.held_apart();
    const auto done = a.refresh(std::nullopt);
    CHECK_FALSE(done.problem.empty());
    CHECK(done.held_again);
    const auto moved = a.machines.machine_id_in(a.uid);
    REQUIRE(moved);
    CHECK(*moved != machine_of("laptop"));
    CHECK_FALSE(a.machines.moving_from(a.uid));
    auto* held = a.node->library(a.uid);
    REQUIRE(held != nullptr);
    CHECK(held->machine() == *moved);
    {
        const auto list = seventhslide::sync::read_members(held->store(), a.uid);
        REQUIRE(list.find(*moved) != nullptr);
        CHECK_FALSE(list.find(*moved)->removed);
    }
    // Not taken: as it was, and apart.
    a.apart = 0;
    held->sync_now();
    REQUIRE(wait_until([&] { return a.apart > 0 && !held->busy(); }));
    CHECK(held->report().apart);
    CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 1);

    a.after_move = nullptr;
    const auto again = a.refresh(std::nullopt);
    CHECK(again.problem.empty());
    CHECK(a.laptop.store.sequences(Numbered::Members, *moved).size() == 1);
    a.check_taken(*moved);
}

TEST_CASE("A copy of a synced library made under an earlier machine id of this computer is not held", "[librarysync][apart]")
{
    // This computer moved from the laptop's id to another, and no move is
    // under way: the old copy, sending as the laptop's id still, is refused.
    ApartLaptop a;
    REQUIRE(a.machines.set_machine_id_in(a.uid, moved_machine_of("laptop")));
    CHECK(a.node->hold(a.uid, a.laptop.root) == nullptr);
    CHECK(a.machines.machine_id_in(a.uid) == moved_machine_of("laptop"));
    // Nor with a move under way from another id.
    REQUIRE(a.machines.start_move_in(a.uid, machine_of("office"), moved_machine_of("laptop")));
    CHECK(a.node->hold(a.uid, a.laptop.root) == nullptr);
}

TEST_CASE("A library apart is taken only once the newest snapshot is all here: before, it does not move",
          "[librarysync][apart]")
{
    ApartLaptop a;
    a.held_apart();
    const auto newest = a.church.store.snapshots().back();
    const auto index = seventhslide::test::read_index(a.laptop.store, newest);
    REQUIRE_FALSE(index.parts.empty());
    a.laptop.store.set_aside_part(index.parts.front().sha256);
    const auto done = a.refresh(std::nullopt);
    CHECK_FALSE(done.problem.empty());
    CHECK_FALSE(done.held_again);
    CHECK(a.machines.machine_id_in(a.uid) == machine_of("laptop"));
    CHECK_FALSE(a.machines.moving_from(a.uid));
    CHECK(a.laptop.store.machines(Numbered::Members).size() == 2);
    CHECK_FALSE(seventhslide::sync::read_members(a.laptop.store, a.uid).find(machine_of("laptop"))->removed);
}

TEST_CASE("A library let go of while it is being taken as the others have it says so, and is taken when held again",
          "[librarysync][apart]")
{
    ApartLaptop a;
    a.held_apart();
    std::optional<seventhslide::link::SyncNode::Refreshed> done;
    a.node->refresh(a.uid, a.dir.path / "copy",
                    [&](const seventhslide::link::SyncNode::Refreshed& out) { done = out; });
    CHECK(a.node->refreshing(a.uid));
    a.node->let_go(a.uid);
    REQUIRE(done);
    CHECK_FALSE(done->problem.empty());
    CHECK_FALSE(done->held_again);
    CHECK_FALSE(a.node->refreshing(a.uid));
    CHECK(a.node->library(a.uid) == nullptr);

    a.held_apart();
    const auto again = a.refresh(std::nullopt);
    CHECK(again.problem.empty());
    const auto moved = a.machines.machine_id_in(a.uid);
    REQUIRE(moved);
    a.check_taken(*moved);
}

TEST_CASE("A library apart whose newest snapshot holds a record it cannot take is not taken, and does not move",
          "[librarysync][apart]")
{
    ApartLaptop a;
    // As the church's, but for a song with a field no library has, and from
    // a higher machine id: the newest.
    const auto church = a.church.store.snapshots().back();
    auto snapshot = seventhslide::test::read_snapshot(a.laptop.store, church);
    const auto song = std::ranges::find_if(snapshot.records, [](const auto& r) { return r.table == "songs" && r.document; });
    REQUIRE(song != snapshot.records.end());
    (*song->document)["no_such_field"] = 1;
    snapshot.machine = "zz";
    const seventhslide::sync::SnapshotName bad{"zz", church.files};
    seventhslide::test::write_snapshot(a.laptop.store, bad, snapshot, SigningKey::generate());
    auto* held = a.held_apart();
    const auto done = a.refresh(std::nullopt);
    CHECK_FALSE(done.problem.empty());
    CHECK_FALSE(done.held_again);
    CHECK(a.machines.machine_id_in(a.uid) == machine_of("laptop"));
    CHECK_FALSE(a.machines.moving_from(a.uid));
    CHECK(a.laptop.store.machines(Numbered::Members).size() == 2);
    CHECK(a.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 1);
    held = a.node->library(a.uid);
    REQUIRE(held != nullptr);
    a.apart = 0;
    held->sync_now();
    REQUIRE(wait_until([&] { return a.apart > 0 && !held->busy(); }));
    CHECK(held->report().apart);
}

TEST_CASE("A problem syncing a library apart leaves it apart", "[librarysync][apart]")
{
    ApartLaptop a;
    auto* held = a.held_apart();
    // The newest snapshot, of a newer SeventhSlide's, cannot be read: a
    // problem until it goes.
    const seventhslide::sync::SnapshotName newer{"zz", 1000};
    a.laptop.store.write_snapshot(newer, R"({"format":999}
{})");
    held->sync_now();
    REQUIRE(wait_until([&] { return !held->report().problem.empty() && !held->busy(); }));
    CHECK(held->report().apart);
    REQUIRE(a.laptop.store.remove_snapshot(newer));
    held->sync_now();
    REQUIRE(wait_until([&] { return held->report().problem.empty() && !held->busy(); }));
    CHECK(held->report().apart);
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

TEST_CASE("A member list that cannot be read again after a sync applied files lets no file go by the list read before",
          "[librarysync]")
{
    HeldBack o;
    auto& sync = o.sync;
    auto& store = o.store;
    auto& faults = o.faults;
    o.make_sync();
    std::optional<seventhslide::test::Scoped> unreadable;
    const auto release = qScopeGuard([&] {
        unreadable.reset();
        faults->clear();
    });
    o.share();
    o.edit_and_snapshot();
    // The laptop has said it holds both: by the list, they may go.
    sync->heard_progress(machine_of("laptop"), {{"church", 2}});
    send_edit(store, o.uid, o.laptop, "UPDATE songs SET key = 'F' WHERE title = 'It Is Well'");

    // The list reads as the sync begins; once it has read the laptop's file
    // to apply it, the list's folder cannot be read.
    std::atomic<bool> armed = false;
    const int laptops_file = faults->add({.ops = {StoreOp::Read},
                                          .under = "changes/" + machine_of("laptop") + "/",
                                          .times = 1,
                                          .before = [&](StoreOp, const std::string&) {
                                              unreadable.emplace(seventhslide::test::unlistable(*faults, "members/"));
                                              armed = true;
                                          }});
    sync->sync_now();
    REQUIRE(wait_until([&] { return armed && !sync->busy(); }));
    CHECK(faults->fired(laptops_file) == 1);
    CHECK(o.window.query_int("SELECT COUNT(*) FROM songs WHERE key = 'F'", -1) == 1);
    CHECK(sync->applied_files()->at(machine_of("laptop")) == 1);
    // The list was read again after, and could not be.
    CHECK(faults->fired(unreadable->ids().front()) > 0);
    // Nothing went by the list read before.
    CHECK(faults->calls(StoreOp::DropChangesThrough) == 0);
    CHECK(store.dropped_through("church") == 0);
    CHECK(store.sequences(Numbered::Changes, "church").size() == 2);

    // Read again, by the list now: they go.
    unreadable.reset();
    sync->sync_now();
    REQUIRE(wait_until([&] { return store.sequences(Numbered::Changes, "church").empty() && !sync->busy(); }));
    CHECK(store.dropped_through("church") == 2);
}

TEST_CASE("A held library whose member list cannot be read is shown so, and the node's timers go on", "[librarysync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    const std::string uid(32, 'a');
    seventhslide::link::SyncNode node({"laptop", "Laptop", SigningKey::generate()},
                                      node_options(machines, dir.path / "node", true));
    auto* lib = node.hold_new(uid, dir.path / uid);
    REQUIRE(lib != nullptr);
    MemberLog(lib->store(), node.identity(uid), uid).found(k_passphrase, k_quick);
    const auto status_of = [&] {
        const auto status = node.status();
        REQUIRE(status["libraries"].size() == 1);
        return status["libraries"][0];
    };
    REQUIRE(wait_until([&] { return status_of()["standing"] == "member"; }));

    // An entry of another computer's that no read gets: a folder in its place.
    const auto entry = seventhslide::library::sync_root(dir.path / uid) / "members" / std::string(32, 'c')
                       / "0000000001.json";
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
    REQUIRE(wait_until([&] { return lib.report().joined && lib.report().problem.empty() && shared(); },
                       seventhslide::test::scaled(30000)));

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
    REQUIRE(wait_until([&] { return lib.report().problem.empty() && shared(); }, seventhslide::test::scaled(30000)));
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
