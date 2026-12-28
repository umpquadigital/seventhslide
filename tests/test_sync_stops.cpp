// A sync that is stopped anywhere (sync/sync_pass.hpp): at each write to its store,
// before it is made and once it is there; at each row it writes; and by a full disk.
// Whatever it was doing, the next goes on from what is on the disk: it ends as one
// that was never stopped, and no file it had written changes.

#include "member_library.hpp"
#include "parish.hpp"

#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <nlohmann/json.hpp>

#include <QSqlQuery>
#include <QString>
#include <QVariant>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using sync::Numbered;
using sync::Role;
using test::k_grace;
using test::k_hope;
using test::k_joy;
using test::k_peace;
using test::MemberLibrary;
using test::Parish;
using test::write;
using Did = MemberLibrary::Did;
using End = sync::Outcome::End;

namespace {

/// A computer about to sync, and one it meets afterwards.
struct World {
    std::unique_ptr<Parish> parish;
    std::unique_ptr<MemberLibrary> alone;
    MemberLibrary* one = nullptr;
    MemberLibrary* other = nullptr;
};

struct Case {
    std::string what;
    std::function<World()> made;
    /// Whether it writes to its store.
    bool writes = true;
};

/// More than there is room for in the pages a small library has.
const std::string k_long(20000, 'L');

/// Each file that is sent holds one record, so that a sync sends several in one go.
void small_files(MemberLibrary& one)
{
    one.with.file_bytes = 1;
    one.start();
}

World parish()
{
    World out;
    out.parish = std::make_unique<Parish>();
    out.one = &out.parish->ada;
    out.other = &out.parish->church;
    small_files(*out.one);
    return out;
}

World first_share()
{
    World out;
    out.alone = std::make_unique<MemberLibrary>("church", std::string(32, 'e'));
    out.one = out.alone.get();
    out.one->found();
    for (const auto& song : {k_hope, k_joy, k_grace}) {
        write(*out.one, song, k_long);
    }
    small_files(*out.one);
    return out;
}

World edit()
{
    auto out = parish();
    write(*out.one, k_joy, "Joy");
    write(*out.one, k_grace, k_long);
    write(*out.one, k_hope, "Hope springs");
    return out;
}

/// What came, and work of its user's, with a copy to make.
World merge()
{
    auto out = parish();
    write(*out.other, k_hope, "Hope of the world");
    write(*out.other, k_joy, "Joy");
    REQUIRE(out.other->sync() == Did::Synced);
    write(*out.one, k_hope, "Hope springs");
    REQUIRE(out.one->sync() == Did::Synced);
    out.one->meet(*out.other);
    write(*out.one, k_grace, k_long);
    return out;
}

World first_join()
{
    auto out = parish();
    out.other->write_snapshot();
    write(*out.other, k_joy, k_long);
    REQUIRE(out.other->sync() == Did::Synced);
    out.alone = std::make_unique<MemberLibrary>("ben", std::string(32, 'e'));
    out.one = out.alone.get();
    out.one->join(*out.other, out.parish->admin);
    return out;
}

World rebuild()
{
    auto out = parish();
    out.parish->ada_is_made_a_viewer();
    out.one->meet(*out.other);
    write(*out.one, k_peace, k_long);
    return out;
}

World move()
{
    auto out = parish();
    out.parish->ada_is_made_a_viewer();
    out.parish->make(*out.one, Role::Editor);
    out.one->meet(*out.other);
    write(*out.one, k_peace, k_long);
    return out;
}

World snapshot_and_letting_go()
{
    auto out = parish();
    write(*out.other, k_joy, "Joy");
    REQUIRE(out.other->sync() == Did::Synced);
    out.other->write_snapshot();
    out.one->meet(*out.other);
    REQUIRE(out.one->sync() == Did::Synced);
    out.other->meet(*out.one);
    write(*out.one, k_grace, k_long);
    out.one->with.snapshot_after = 1;
    out.one->start();
    return out;
}

/// Every record and what it says.
std::map<sync::RecordId, nlohmann::json> records(MemberLibrary& of)
{
    std::map<sync::RecordId, nlohmann::json> out;
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(of.db, table)) {
            out.emplace(sync::RecordId{std::string(table), key}, *db::read_record(of.db, table, key));
        }
    }
    return out;
}

/// Every change file in ``one``'s store.
std::map<sync::FileId, std::string> files(MemberLibrary& one)
{
    std::map<sync::FileId, std::string> out;
    for (const auto& machine : one.store().machines(Numbered::Changes)) {
        for (const auto n : one.store().sequences(Numbered::Changes, machine)) {
            out.emplace(sync::FileId{machine, n}, one.store().read(Numbered::Changes, machine, n));
        }
    }
    return out;
}

/// The two meet until each has all; the records of ``one`` then.
std::map<sync::RecordId, nlohmann::json> ended(World& world)
{
    auto& one = *world.one;
    for (int i = 0; i < 3; ++i) {
        REQUIRE_FALSE(one.sync() == Did::Failed);
        if (world.other != nullptr) {
            world.other->meet(one);
            REQUIRE(world.other->sync() == Did::Synced);
            one.meet(*world.other);
        }
    }
    CHECK(one.sync() == Did::Synced);
    CHECK(one.outcome.waits.empty());
    CHECK(one.outcome.refused.empty());
    if (world.other != nullptr) {
        check_same(one, *world.other);
    } else {
        static_cast<void>(one.whole());
    }
    return records(one);
}

/// Goes on after a stop.
void goes_on(World& world, const std::map<sync::RecordId, nlohmann::json>& unstopped)
{
    // As they are they may have gone to others.
    const auto written = files(*world.one);
    CHECK(ended(world) == unstopped);
    const auto now = files(*world.one);
    for (const auto& [file, text] : written) {
        if (const auto there = now.find(file); there != now.end()) {
            CAPTURE(file.machine, file.sequence);
            CHECK(there->second == text);
        }
    }
}

/// Fails the ``nth`` row written from now on, and each after it.
void stop_at_row(db::Database& db, int nth)
{
    db.exec("CREATE TEMP TABLE rows_left (n INTEGER)");
    db.exec("INSERT INTO rows_left VALUES (" + std::to_string(nth) + ")");
    std::vector<std::string> tables;
    QSqlQuery q(db.handle());
    REQUIRE(q.exec(QStringLiteral("SELECT name FROM pragma_table_list WHERE schema = 'main' AND type = 'table' "
                                  "AND name NOT LIKE 'sqlite_%'")));
    while (q.next()) {
        tables.push_back(q.value(0).toString().toStdString());
    }
    q.finish();
    for (const auto& table : tables) {
        for (const std::string work : {"INSERT", "UPDATE", "DELETE"}) {
            db.exec("CREATE TEMP TRIGGER stop_" + work + "_" + table + " BEFORE " + work + " ON main.\"" + table
                    + "\" BEGIN UPDATE rows_left SET n = n - 1; "
                      "SELECT RAISE(ABORT, 'stopped') FROM rows_left WHERE n <= 0; END");
        }
    }
}
void go_on(db::Database& db)
{
    std::vector<std::string> triggers;
    QSqlQuery q(db.handle());
    REQUIRE(q.exec(QStringLiteral("SELECT name FROM temp.sqlite_master WHERE type = 'trigger'")));
    while (q.next()) {
        triggers.push_back(q.value(0).toString().toStdString());
    }
    q.finish();
    for (const auto& name : triggers) {
        db.exec("DROP TRIGGER temp.\"" + name + "\"");
    }
    db.exec("DROP TABLE temp.rows_left");
}

const std::vector<Case>& cases()
{
    static const std::vector<Case> all{
        {"the first share", first_share},
        {"an edit", edit},
        {"what came, and work", merge},
        {"the first join", first_join, false},
        {"a library built anew", rebuild, false},
        {"a move", move},
        {"a snapshot, and files let go of", snapshot_and_letting_go},
    };
    return all;
}

}  // namespace

TEST_CASE("A sync stopped at any write to its store is gone on with", "[sync][pass][stops]")
{
    const auto& now = cases()[GENERATE(range(std::size_t{0}, std::size_t{7}))];
    if (!now.writes) {
        return;
    }
    const bool landed = GENERATE(false, true);
    CAPTURE(now.what, landed);
    auto plain = now.made();
    const auto unstopped = ended(plain);
    int stops = 0;
    for (bool stopped = true; stopped; ++stops) {
        CAPTURE(stops);
        auto world = now.made();
        world.one->start_and_stop(stops + 1, landed);
        stopped = false;
        try {
            static_cast<void>(world.one->sync());
        } catch (const test::AppStops&) {
            stopped = true;
        }
        world.one->start();
        goes_on(world, unstopped);
        REQUIRE(stops < 100);
    }
    CHECK(stops > 1);
}

TEST_CASE("A sync stopped at any row it writes is gone on with", "[sync][pass][stops]")
{
    const auto& now = cases()[GENERATE(range(std::size_t{0}, std::size_t{7}))];
    CAPTURE(now.what);
    auto plain = now.made();
    const auto unstopped = ended(plain);
    int stops = 0;
    for (bool stopped = true; stopped; ++stops) {
        CAPTURE(stops);
        auto world = now.made();
        stop_at_row(world.one->db, stops + 1);
        stopped = world.one->sync() == Did::Failed;
        go_on(world.one->db);
        // The app may go on as well as start again.
        if (stops % 2 == 0) {
            world.one->start();
        }
        goes_on(world, unstopped);
        REQUIRE(stops < 1000);
    }
    CHECK(stops > 5);
}

TEST_CASE("A sync that a full disk stopped is gone on with once there is room", "[sync][pass][stops]")
{
    const auto& now = cases()[GENERATE(range(std::size_t{0}, std::size_t{7}))];
    const bool store_too = GENERATE(false, true);
    CAPTURE(now.what, store_too);
    auto plain = now.made();
    const auto unstopped = ended(plain);
    auto world = now.made();
    auto& one = *world.one;
    if (store_too) {
        auto full = std::make_shared<test::FaultPlan>();
        test::FaultRule rule;
        rule.fault = test::Fault::WriteFails;
        full->add(rule);
        one.start_with(full);
    }
    // No page is left, and no free one.
    one.db.exec("VACUUM");
    one.db.exec("PRAGMA max_page_count = 1");
    const auto did = one.sync();
    // The rows a library is built anew from may take the room of those before.
    CHECK((did == Did::Failed || !one.outcome.snapshot_problem.empty() || now.what == "a library built anew"));
    one.db.exec("PRAGMA max_page_count = 1000000");
    if (store_too) {
        one.start();
    }
    goes_on(world, unstopped);
}
