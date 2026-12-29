// What syncing a large library takes: memory, time, how long a window that saves
// meanwhile waits, and how long the app takes to quit. Every step says its time and the
// most memory the program had, so each is a run of its own:
//
//   export SEVENTHSLIDE_BENCH_DIR=/tmp/sync-sizes SEVENTHSLIDE_BENCH_SONGS=2000
//   ./seventhslide_bench_sync_memory "bench: sync memory: make"
//   for step in nothing share write join "catch up"; do
//       ./seventhslide_bench_sync_memory "bench: sync memory: $step"
//   done
//   ./seventhslide_bench_sync_memory "bench: sync time: make"
//   ./seventhslide_bench_sync_memory "[.sync_time]"
//   ./seventhslide_bench_sync_memory "[.sync_waits]"
//   ./seventhslide_bench_sync_memory "[.sync_quit]"
//
// "nothing" is what the program takes before any of it. The first library is 10 Bibles
// and as many songs as said. ``[.sync_waits]`` and ``[.sync_quit]`` go by it too, and the
// waits by the second. A slow computer: ``taskset -c 0``, or less than that by
// ``systemd-run --user --scope -p CPUQuota=50%``.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/state_tables.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/shared_log.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "member_test_helpers.hpp"
#include "node_test_helpers.hpp"
#include "test_qt_app.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace {

namespace fs = std::filesystem;
namespace sync = seventhslide::sync;
using seventhslide::db::Database;
using sync::Numbered;
using End = sync::Outcome::End;

fs::path bench_dir()
{
    seventhslide::test::ensure_qt_application();
    const char* dir = std::getenv("SEVENTHSLIDE_BENCH_DIR");
    REQUIRE(dir != nullptr);
    return dir;
}

int songs_wanted()
{
    const char* songs = std::getenv("SEVENTHSLIDE_BENCH_SONGS");
    return songs != nullptr ? std::atoi(songs) : 2000;
}

/// The most memory this program had so far, in MB; 0 where it is not known.
long peak_mb()
{
#ifdef _WIN32
    return 0;
#else
    rusage use{};
    getrusage(RUSAGE_SELF, &use);
#ifdef __APPLE__
    return use.ru_maxrss / 1000000;
#else
    return use.ru_maxrss / 1000;
#endif
#endif
}

template <typename F>
double seconds_of(F&& f)
{
    const auto start = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void say(const std::string& what, double seconds)
{
    std::cout << what << ": " << seconds << " s, peak " << peak_mb() << " MB" << std::endl;
}

/// ``from`` copied to ``to``, a file or a folder, replacing what was there.
void fresh_copy(const fs::path& from, const fs::path& to)
{
    fs::remove_all(to);
    fs::copy(from, to, fs::copy_options::recursive);
}

std::int64_t bytes_in(const fs::path& folder)
{
    std::int64_t bytes = 0;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        bytes += entry.is_regular_file() ? static_cast<std::int64_t>(entry.file_size()) : 0;
    }
    return bytes;
}

/// The computer called ``name`` with its library in a folder, each run of the program the
/// same one.
class Computer {
public:
    Computer(fs::path root, const std::string& name)
        : db(Database::open_file(root / "library.db")), store(root / "sync"), me(seventhslide::test::named(name)),
          root_(std::move(root))
    {
        with.media = root_ / "media";
    }
    /// A new one, with nothing of a library.
    static void make(const fs::path& root, bool joins)
    {
        fs::remove_all(root);
        fs::create_directories(root);
        auto db = Database::open_file(root / "library.db");
        seventhslide::db::ensure_schema(db);
        seventhslide::db::create_state_tables(db);
        if (joins) {
            db.exec("DELETE FROM library_meta");
            db.exec("DELETE FROM sync_outbox");
        }
    }

    /// Syncs once, connected to others who have no more to give.
    sync::Outcome run()
    {
        if (!pass_) {
            pass_ = std::make_unique<sync::SyncPass>(db, store, library(), me, with);
        }
        auto out = pass_->run({.settled = true});
        INFO(out.problem);
        REQUIRE(out.end == End::Synced);
        return out;
    }
    /// The library its list is of.
    [[nodiscard]] std::string library()
    {
        std::ifstream in(root_ / "library");
        std::string uid;
        in >> uid;
        return uid;
    }
    void is_of(const std::string& uid) { std::ofstream(root_ / "library") << uid; }
    /// All ``from`` has in its store that this one has not.
    void take(const Computer& from)
    {
        fs::copy(from.root_ / "sync", root_ / "sync",
                 fs::copy_options::recursive | fs::copy_options::skip_existing);
    }

    Database db;
    sync::FolderStore store;
    sync::Identity me;
    sync::SyncWith with{.media = {}, .pieces = sync::PieceHashes({})};

private:
    fs::path root_;
    std::unique_ptr<sync::SyncPass> pass_;
};

/// ``church`` puts its library online, and those named, each in a folder beside it, join
/// its list.
void put_online(Computer& church, const fs::path& dir, const std::vector<std::string>& joiners)
{
    const auto uid = seventhslide::db::library_uid(church.db);
    church.is_of(uid);
    seventhslide::test::MemberLog log(church.store, church.me, uid);
    const auto admin = log.found("mustard seed faith", seventhslide::crypto::k_box_params_quick).admin;
    for (const auto& name : joiners) {
        Computer::make(dir / name, true);
        Computer joiner(dir / name, name);
        joiner.is_of(uid);
        const auto code = log.invite(sync::Role::Editor, "2099-01-01T00:00:00Z", admin);
        seventhslide::test::MemberLog(joiner.store, joiner.me, uid).join(sync::read_invite(code));
        seventhslide::test::copy_member_entries(joiner.store, church.store);
    }
    for (const auto& name : joiners) {
        Computer joiner(dir / name, name);
        seventhslide::test::copy_member_entries(church.store, joiner.store);
    }
}

void add_bibles(Database& db, int first, int count)
{
    for (int b = first; b < first + count; ++b) {
        const auto id = std::to_string(b);
        db.exec("INSERT INTO bibles (id, name) VALUES (" + id + ", 'Bible " + id + "')");
        db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 31102) "
                "INSERT INTO verses (bible_id, book, chapter, verse_num, text) SELECT "
                + id
                + ", 'Book ' || (i / 1000), (i / 30) % 150 + 1, i % 30 + 1, "
                  "substr(replace(hex(randomblob(70)), '0', ' '), 1, 130) FROM n");
    }
}

/// ``count`` songs called ``title`` and a number, each of ``size`` letters.
void add_songs(Database& db, const std::string& title, int count, int size)
{
    if (count == 0) {
        return;
    }
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(count)
            + ") INSERT INTO songs (title, lyrics) SELECT '" + title + " ' || i, '[V1]\n' || substr(replace(hex(randomblob("
            + std::to_string(size / 2) + ")), '0', ' '), 1, " + std::to_string(size) + ") FROM n");
}

/// Lines of a service, each naming what it shows.
void add_items(Database& db, int count)
{
    db.exec("INSERT INTO services (name) VALUES ('Long')");
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(count)
            + ") INSERT INTO service_items (service_id, order_num, item_type, data) SELECT (SELECT MAX(id) FROM services), "
              "i, 'song', json_object('title', 'Hymn ' || i, 'key', 'G') FROM n");
}

void add_pictures(Database& db, int count)
{
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(count)
            + ") INSERT INTO image_files (filename, display_name) SELECT 'more' || i || '.png', 'More ' || i FROM n");
}

}  // namespace

TEST_CASE("bench: sync memory: make", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    fs::remove_all(dir);
    Computer::make(dir / "unshared", false);
    {
        auto db = Database::open_file(dir / "unshared" / "library.db");
        add_bibles(db, 1, 10);
        add_songs(db, "Hymn", songs_wanted(), 2000);
    }
    fresh_copy(dir / "unshared", dir / "church");
    {
        Computer church(dir / "church", "church");
        put_online(church, dir, {"laptop", "office"});
    }
    fresh_copy(dir / "church", dir / "online");
    {
        Computer church(dir / "church", "church");
        church.run();
        // The laptop has it all, then goes away.
        Computer laptop(dir / "laptop", "laptop");
        laptop.take(church);
        laptop.run();
        church.take(laptop);
    }
    fresh_copy(dir / "church", dir / "church-together");
    {
        // Meanwhile a few songs change, a snapshot is written, and the files it holds go.
        Computer church(dir / "church", "church");
        church.db.exec("UPDATE songs SET key = 'A' WHERE title IN ('Hymn 5', 'Hymn 500', 'Hymn 1500')");
        church.with.snapshot_after = 1;
        REQUIRE(church.run().snapshot);
        for (const auto& machine : church.store.machines(Numbered::Changes)) {
            church.store.drop_changes_through(machine, church.store.sequences(Numbered::Changes, machine).back());
        }
        Computer office(dir / "office", "office");
        office.take(church);
    }
    std::cout << "sync folder with one snapshot: " << bytes_in(dir / "office" / "sync") / 1000000 << " MB\n";
}

TEST_CASE("bench: sync memory: nothing", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    Computer::make(dir / "run", false);
    say("nothing", 0);
}

TEST_CASE("bench: sync memory: share", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "online", dir / "run");
    Computer church(dir / "run", "church");
    say("first share", seconds_of([&] { church.run(); }));
    CHECK(seventhslide::db::marked_records(church.db).empty());
    std::cout << "  in files: " << bytes_in(dir / "run" / "sync") / 1000000 << " MB\n";
}

TEST_CASE("bench: sync memory: write", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "church-together", dir / "run");
    Computer church(dir / "run", "church");
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Hymn 5'");
    church.with.snapshot_after = 1;
    say("write a snapshot", seconds_of([&] { CHECK(church.run().snapshot); }));
}

TEST_CASE("bench: sync memory: join", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "office", dir / "run");
    Computer office(dir / "run", "office");
    say("join by a snapshot", seconds_of([&] { office.run(); }));
    CHECK(office.db.query_int64("SELECT COUNT(*) FROM verses", 0) == 311020);
}

TEST_CASE("bench: sync memory: catch up", "[.bench][.sync_memory]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "laptop", dir / "run");
    Computer laptop(dir / "run", "laptop");
    laptop.take(Computer(dir / "church", "church"));
    say("catch up by a snapshot", seconds_of([&] { laptop.run(); }));
    CHECK(laptop.db.query_int64("SELECT COUNT(*) FROM songs WHERE key = 'A'", 0) == 3);
}

// The time a sync takes on a library of a church's size: 5,000 songs, 300 services of 12
// items, 5,000 pictures in 50 folders, and a profile naming 3,000 songs. Each step after
// "make" is timed on fresh copies.

namespace {

void fill_church(Database& db)
{
    add_songs(db, "Hymn", 5000, 1200);
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 300) "
            "INSERT INTO services (id, name) SELECT i, 'Service ' || i FROM n");
    db.exec("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 3599) "
            "INSERT INTO service_items (service_id, order_num, item_type, data) "
            "SELECT i / 12 + 1, i % 12, 'song', (SELECT json_object('title', title, 'lyrics', lyrics) FROM songs "
            "WHERE id = (i * 7) % 5000 + 1) FROM n");
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 50) "
            "INSERT INTO image_folders (id, name) SELECT i, 'Folder ' || i FROM n");
    db.exec("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 4999) "
            "INSERT INTO image_files (filename, display_name) SELECT 'p' || i || '.png', 'Picture ' || i FROM n");
    db.exec("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 4999) "
            "INSERT INTO image_folder_items (folder_id, filename, sort_order) "
            "SELECT i / 100 + 1, 'p' || i || '.png', i % 100 FROM n");
    db.exec("INSERT INTO style_profiles (id, name, data) SELECT 1, 'Default', "
            "json_object('songs', json((WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 3000) "
            "SELECT json_group_object(i, json_object('main', 't1')) FROM n)))");
}

}  // namespace

TEST_CASE("bench: sync time: make", "[.bench][.sync_make]")
{
    const auto dir = bench_dir() / "time";
    fs::remove_all(dir);
    Computer::make(dir / "church", false);
    {
        Computer church(dir / "church", "church");
        fill_church(church.db);
        put_online(church, dir, {"laptop"});
    }
    fresh_copy(dir / "church", dir / "online");
    Computer church(dir / "church", "church");
    church.with.snapshot_after = 1000000;
    church.run();
    {
        Computer laptop(dir / "laptop", "laptop");
        laptop.take(church);
    }
    fresh_copy(dir / "laptop", dir / "joined");
    {
        Computer laptop(dir / "laptop", "laptop");
        laptop.with.snapshot_after = 1000000;
        laptop.run();
        REQUIRE(laptop.db.query_int64("SELECT COUNT(*) FROM songs", 0) == 5000);
    }
    // 200 goes, each of two songs edited, one added and a service item deleted.
    for (int i = 0; i < 200; ++i) {
        church.db.exec("UPDATE songs SET key = 'K" + std::to_string(i) + "' WHERE id IN ("
                       + std::to_string(i * 13 % 5000 + 1) + ", " + std::to_string(i * 29 % 5000 + 1) + ")");
        church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('New " + std::to_string(i) + "', '[V1]\nline')");
        church.db.exec("DELETE FROM service_items WHERE id = " + std::to_string(i * 17 + 1));
        church.run();
    }
}

TEST_CASE("bench: sync time: share everything", "[.bench][.sync_time]")
{
    const auto dir = bench_dir() / "time";
    fresh_copy(dir / "online", dir / "run");
    Computer church(dir / "run", "church");
    say("share everything", seconds_of([&] { church.run(); }));
}

TEST_CASE("bench: sync time: join by replaying", "[.bench][.sync_time]")
{
    const auto dir = bench_dir() / "time";
    fresh_copy(dir / "joined", dir / "run");
    Computer laptop(dir / "run", "laptop");
    laptop.with.snapshot_after = 1000000;
    say("join by change files", seconds_of([&] { laptop.run(); }));
    CHECK(laptop.db.query_int64("SELECT COUNT(*) FROM songs", 0) == 5000);
}

TEST_CASE("bench: sync time: 200 files", "[.bench][.sync_time]")
{
    const auto dir = bench_dir() / "time";
    // Edited here meanwhile: nothing, every song, or the items of 25 services, whose
    // table points at the songs the files add and the items they delete.
    const std::pair<const char*, const char*> edits[] = {
        {"nothing edited", ""},
        {"5,000 songs edited", "UPDATE songs SET comments = 'laptop'"},
        {"300 service items edited", "UPDATE service_items SET data = '{}' WHERE service_id <= 25"},
    };
    for (const auto& [what, edit] : edits) {
        for (const bool incoming : {false, true}) {
            fresh_copy(dir / "laptop", dir / "run");
            Computer laptop(dir / "run", "laptop");
            laptop.with.snapshot_after = 1000000;
            if (*edit != '\0') {
                laptop.db.exec(edit);
            }
            if (incoming) {
                laptop.take(Computer(dir / "church", "church"));
            }
            int applied = 0;
            say(std::string(incoming ? "200 files, " : "no files, ") + what,
                seconds_of([&] { applied = laptop.run().files_applied; }));
            CHECK(applied == (incoming ? 200 : 0));
        }
    }
}

namespace {

/// A sync of ``computer``, whose library is at ``root``, as a window saves all the while,
/// but where the sync said that it holds the library long: how long a save waited. The
/// window gives one up after 5 s; here it waits on, to be measured.
void sync_beside_a_window(const std::string& what, Computer& computer, const fs::path& root)
{
    std::atomic<bool> held{false};
    std::atomic<bool> done{false};
    int told = 0;
    const auto began = std::chrono::steady_clock::now();
    const auto now = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
    std::ostringstream when;
    computer.with.holds_long = [&](bool holds) {
        held = holds;
        told += holds ? 1 : 0;
        when << (holds ? " held from " : " to ") << now();
    };
    int saves = 0;
    int given_up = 0;
    double longest = 0;
    double longest_from = 0;
    std::thread window([&] {
        auto db = Database::open_file(root / "library.db");
        db.set_busy_timeout(600000);
        while (!done) {
            if (!held) {
                const auto from = now();
                const auto took = seconds_of([&] {
                    db.exec("UPDATE songs SET comments = 'save " + std::to_string(saves)
                            + "' WHERE id = (SELECT MIN(id) FROM songs)");
                });
                ++saves;
                if (took > longest) {
                    longest = took;
                    longest_from = from;
                }
                given_up += took > seventhslide::db::k_busy_timeout_ms / 1000.0 ? 1 : 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
    const auto took = seconds_of([&] { computer.run(); });
    done = true;
    window.join();
    say(what, took);
    std::cout << "  " << saves << " saves, the longest waited " << longest << " s, from " << longest_from << "; given up: " << given_up
              << "; said to be held " << told << " times" << when.str() << std::endl;
}

/// What ``church`` sent last, as the files are.
void say_sent(Computer& church, std::int64_t before, const fs::path& root)
{
    std::cout << "  sent: " << static_cast<double>(bytes_in(root / "sync" / "changes") - before) / 1e6 << " MB, "
              << church.store.sequences(Numbered::Changes, church.me.machine).size() << " files in all\n";
}

}  // namespace

TEST_CASE("bench: sync waits: what one sends and another takes", "[.bench][.sync_waits]")
{
    const auto dir = bench_dir();
    const std::pair<const char*, std::function<void(Database&)>> goes[] = {
        {"one song", [](Database& db) { db.exec("UPDATE songs SET key = 'B' WHERE title = 'Hymn 7'"); }},
        {"one Bible", [](Database& db) { add_bibles(db, 11, 1); }},
        {"just under 16 MB of text", [](Database& db) { add_songs(db, "Long", 1550, 10000); }},
        {"60,000 small records", [](Database& db) { add_pictures(db, 60000); }},
        {"10,000 small records", [](Database& db) { add_pictures(db, 10000); }},
        // These just under what is said to hold it long (``SyncWith::long_go_bytes``).
        {"7,500 small records", [](Database& db) { add_pictures(db, 7500); }},
        {"7,000 short songs", [](Database& db) { add_songs(db, "Short", 7000, 40); }},
        {"7,000 service items", [](Database& db) { add_items(db, 7000); }},
        {"19 MB of text", [](Database& db) { add_songs(db, "Long", 1840, 10000); }},
        {"5 Bibles and 5,000 songs",
         [](Database& db) {
             add_bibles(db, 11, 5);
             add_songs(db, "Other", 5000, 1200);
         }},
    };
    for (const auto& [what, edit] : goes) {
        fresh_copy(dir / "church-together", dir / "run");
        fresh_copy(dir / "laptop", dir / "run-laptop");
        Computer church(dir / "run", "church");
        const auto before = bytes_in(dir / "run" / "sync" / "changes");
        edit(church.db);
        sync_beside_a_window(std::string("sends ") + what, church, dir / "run");
        say_sent(church, before, dir / "run");
        Computer laptop(dir / "run-laptop", "laptop");
        laptop.take(church);
        sync_beside_a_window(std::string("takes ") + what, laptop, dir / "run-laptop");
    }
}

TEST_CASE("bench: sync waits: a delete", "[.bench][.sync_waits]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "church-together", dir / "run");
    fresh_copy(dir / "laptop", dir / "run-laptop");
    Computer church(dir / "run", "church");
    Computer laptop(dir / "run-laptop", "laptop");
    add_pictures(church.db, 7500);
    church.run();
    laptop.take(church);
    laptop.run();
    const auto before = bytes_in(dir / "run" / "sync" / "changes");
    church.db.exec("DELETE FROM image_files WHERE filename IN (SELECT filename FROM image_files ORDER BY rowid DESC LIMIT 7500)");
    sync_beside_a_window("sends 7,500 small records deleted", church, dir / "run");
    say_sent(church, before, dir / "run");
    laptop.take(church);
    sync_beside_a_window("takes 7,500 small records deleted", laptop, dir / "run-laptop");
}

TEST_CASE("bench: sync waits: a snapshot after long away", "[.bench][.sync_waits]")
{
    const auto dir = bench_dir();
    fresh_copy(dir / "laptop", dir / "run-laptop");
    Computer laptop(dir / "run-laptop", "laptop");
    laptop.take(Computer(dir / "church", "church"));
    sync_beside_a_window("takes a snapshot", laptop, dir / "run-laptop");
}

TEST_CASE("bench: sync waits: a first share", "[.bench][.sync_waits]")
{
    const auto dir = bench_dir();
    {
        fresh_copy(dir / "online", dir / "run");
        Computer church(dir / "run", "church");
        sync_beside_a_window("first share of the whole library", church, dir / "run");
        say_sent(church, 0, dir / "run");
    }
    if (fs::exists(dir / "time" / "online")) {  // "bench: sync time: make" made it
        fresh_copy(dir / "time" / "online", dir / "run");
        Computer church(dir / "run", "church");
        sync_beside_a_window("first share of a church's songs, services and pictures", church, dir / "run");
        say_sent(church, 0, dir / "run");
    }
    for (const bool small : {false, true}) {
        Computer::make(dir / "run", false);
        Computer church(dir / "run", "church");
        add_songs(church.db, "Hymn", 1, 100);
        small ? add_pictures(church.db, 60000) : add_songs(church.db, "Long", 1550, 10000);
        put_online(church, dir, {});
        sync_beside_a_window(small ? "first share of small records" : "first share of text", church, dir / "run");
        say_sent(church, 0, dir / "run");
    }
}

TEST_CASE("bench: sync share: a first share alone, songs of 12 KB and a church's library", "[.bench][.sync_share]")
{
    const auto dir = bench_dir();
    const auto share = [&](const std::string& what) {
        Computer church(dir / "run", "church");
        double held_from = -1;
        const auto began = std::chrono::steady_clock::now();
        const auto now = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
        double held = 0;
        church.with.holds_long = [&](bool holds) {
            held += holds ? 0 : now() - held_from;
            held_from = now();
        };
        const auto cpu = std::clock();
        say("first share of " + what, seconds_of([&] { church.run(); }));
        std::cout << "  said to be held " << held << " s; cpu "
                  << static_cast<double>(std::clock() - cpu) / CLOCKS_PER_SEC << " s\n";
        say_sent(church, 0, dir / "run");
    };
    {
        Computer::make(dir / "run", false);
        Computer church(dir / "run", "church");
        add_songs(church.db, "Hymn", 2000, 12000);
        put_online(church, dir, {});
    }
    share("2,000 songs of 12 KB");
    fresh_copy(dir / "online", dir / "run");
    share("10 Bibles and 2,000 songs");
}

TEST_CASE("bench: sync quit: the app quits at any moment of a first share", "[.bench][.sync_quit]")
{
    using seventhslide::test::node_fixture::NodeHost;
    const auto dir = bench_dir() / "quit";
    const auto library = bench_dir() / "unshared" / "library.db";
    for (const bool media : {false, true}) {
        fs::remove_all(dir);
        const auto root = dir / "church" / "library";
        const auto pictures = seventhslide::library::media_root(root) / "images";
        fs::create_directories(pictures);
        if (media) {
            // 2 GB: twenty names for one file.
            const auto file = pictures / "m0.png";
            {
                std::ofstream out(file, std::ios::binary);
                std::string mb(1024 * 1024, '\0');
                for (int i = 0; i < 100; ++i) {
                    std::generate(mb.begin(), mb.end(), [n = static_cast<unsigned>(i)]() mutable {
                        n = n * 1103515245U + 12345U;
                        return static_cast<char>(n >> 16U);
                    });
                    out << mb;
                }
            }
            for (int i = 1; i < 20; ++i) {
                fs::create_hard_link(file, pictures / ("m" + std::to_string(i) + ".png"));
            }
        }
        double longest = 0;
        for (int moment = 0; moment < 20; ++moment) {
            fs::copy_file(library, seventhslide::library::database_file(root), fs::copy_options::overwrite_existing);
            for (const auto* rest : {"-wal", "-shm"}) {
                fs::remove(seventhslide::library::database_file(root).string() + rest);
            }
            fs::remove_all(seventhslide::library::sync_root(root));
            std::string uid;
            {
                auto db = Database::open_file(seventhslide::library::database_file(root));
                uid = seventhslide::db::library_uid(db);
                for (int i = 0; media && i < 20; ++i) {
                    db.exec("INSERT INTO image_files (filename, display_name) VALUES ('m" + std::to_string(i)
                            + ".png', 'Picture')");
                }
            }
            auto host = std::make_unique<NodeHost>("church", dir / "church" / ("run" + std::to_string(moment)),
                                                   seventhslide::test::node_fixture::NodeTimes{});
            host->start(10000);
            REQUIRE(seventhslide::test::node_fixture::put_online(*host, uid, root, 60000).has_value());
            seventhslide::test::run_events_for(moment * 150);
            const auto took = seconds_of([&] { host.reset(); });
            std::cout << "  after " << moment * 150 << " ms: " << took << " s" << std::endl;
            longest = std::max(longest, took);
        }
        say(std::string("quitting") + (media ? " with 2 GB of media" : "") + ", the longest", longest);
    }
}

// A church's shared log after years, against none: "changes" entries as each send notes one.
TEST_CASE("bench: sync log: a library with a long shared log", "[.bench][.sync_log]")
{
    namespace fixture = seventhslide::test::node_fixture;
    const auto dir = bench_dir() / "log";
    const auto library = bench_dir() / "unshared" / "library.db";
    for (const int entries : {0, 2000, 50000}) {
        fs::remove_all(dir);
        const auto root = dir / "church" / "library";
        fs::create_directories(seventhslide::library::media_root(root));
        fs::copy_file(library, seventhslide::library::database_file(root));
        const auto song = [&](const std::string& title) {
            Database::open_file(seventhslide::library::database_file(root))
                .exec("INSERT INTO songs (title, lyrics) VALUES ('" + title + "', 'x')");
        };
        const auto uid = [&] {
            auto db = Database::open_file(seventhslide::library::database_file(root));
            return seventhslide::db::library_uid(db);
        }();
        fixture::NodeHost church("church", dir / "church" / "run", fixture::NodeTimes{});
        church.start(10000);
        const auto founded = fixture::put_online(church, uid, root, 60000);
        REQUIRE(founded.has_value());
        const auto sent = [&] { return church.library(uid)->report().changes_sent; };
        REQUIRE(seventhslide::test::wait_until([&] { return sent() > 0; }, 120000));
        REQUIRE(church.says_address(10000));
        const auto wrote = fixture::run_on(
            *church.library(uid),
            [&](sync::SyncStore& store, const sync::Identity& me) {
                const auto folder = seventhslide::library::sync_root(root) / "log" / me.machine;
                const auto name = fs::directory_iterator(folder)->path().filename().string();
                const auto digits = name.find_first_not_of("0123456789");
                auto entry = sync::read_log_entry(store.read(Numbered::Log, me.machine, 1)).entry;
                const auto first = store.sequences(Numbered::Log, me.machine).back();
                for (int i = 1; i <= entries; ++i) {
                    entry.sequence = first + i;
                    entry.order = first + i;
                    const auto number = std::to_string(entry.sequence);
                    std::ofstream(folder / (std::string(digits - number.size(), '0') + number + name.substr(digits)),
                                  std::ios::binary)
                        << sync::seal(sync::log_entry_to_json(entry, uid),
                                                      {{sync::k_signed_as_computer, &me.key}});
                }
                return nlohmann::json{{"ok", true}};
            },
            300000);
        REQUIRE((wrote && wrote->value("ok", false)));
        church.stop();
        std::cout << entries << " log entries" << std::endl;
        const auto until = [&](const std::string& what, const std::function<bool()>& done) {
            bool well = false;
            say("  " + what, seconds_of([&] { well = seventhslide::test::wait_until([&] { return done(); }, 300000); }));
            CHECK(well);
        };
        song("Written while it was off");
        say("  start", seconds_of([&] { church.start(10000); }));
        until("start, to what was written meanwhile sent", [&] { return sent() > 0; });
        seventhslide::test::run_events_for(1000);
        const auto before = sent();
        const auto cpu = std::clock();
        song("Written now");
        until("one change, to sent", [&] { return sent() > before; });
        std::cout << "  cpu of that: " << static_cast<double>(std::clock() - cpu) / CLOCKS_PER_SEC << " s\n";
        {
            fixture::NodeHost laptop("laptop", dir / "laptop", fixture::NodeTimes{});
            laptop.start(10000);
            const auto joined = fixture::join_by_invite(church, uid, founded->admin, laptop, dir / "laptop" / "library", 60000);
            INFO(joined.problem);
            REQUIRE(joined.library != nullptr);
            // As the app opens one joined there (``SyncController::all_here``).
            until("join, to a library that opens", [&] {
                const auto report = joined.library->report();
                return report.arrived && report.settled && !joined.library->busy()
                       && laptop.node().link().has_all_of(uid);
            });
            sync::FolderStore store(seventhslide::library::sync_root(dir / "laptop" / "library"));
            const auto here = [&] {
                std::size_t all = 0;
                for (const auto& machine : store.machines(Numbered::Log)) {
                    all += store.sequences(Numbered::Log, machine).size();
                }
                return all;
            };
            std::cout << "  of its log there: " << here() << std::endl;
            int rounds = 0;
            for (auto last = here(); last <= static_cast<std::size_t>(entries) && rounds < 6; ++rounds) {
                const auto cpu_before = std::clock();
                seventhslide::test::run_events_for(5000);
                const auto now = here();
                std::cout << "  log entries in 5 s: " << now - last
                          << ", cpu " << static_cast<double>(std::clock() - cpu_before) / CLOCKS_PER_SEC << " s\n";
                REQUIRE(now > last);
                last = now;
            }
        }
        std::cout << "  peak " << peak_mb() << " MB" << std::endl;
    }
}
