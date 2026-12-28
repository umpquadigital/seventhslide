// Libraries joined by snapshots (sync/library_state.hpp): one that joins, comes
// back after a long time or is built anew holds what the change files in the
// snapshots make, whatever else comes beside them, and keeps its user's work.

#include "random_edits.hpp"
#include "snapshots.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"
#include "synced_library.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide;
using sync::FileChanges;
using sync::RecordId;
using test::arrived;
using test::Computer;
using test::files_of;
using test::Library;
using test::snapshot_of;
using test::uid;

namespace {

const RecordId k_hope{"songs", uid('1')};
const RecordId k_joy{"songs", uid('2')};
const RecordId k_grace{"songs", uid('3')};
const RecordId k_profile{"style_profiles", uid('4')};
const RecordId k_easter{"freeform_folders", uid('5')};
const RecordId k_week{"freeform_folders", uid('6')};
const RecordId k_notes{"freeform_items", uid('7')};
const RecordId k_album{"image_folders", uid('8')};
const RecordId k_picture{"image_files", "a.png"};
const RecordId k_entry{"image_folder_items", uid('8') + "/a.png"};

/// A style profile's data, with a theme for ``song``.
nlohmann::json theme_for(const RecordId& song)
{
    return nlohmann::json{{"songs", {{song.key, {{"main", "t1"}}}}}}.dump();
}

/// What Ada's library begins with.
void fill(Computer& ada)
{
    ada.create(k_hope, {{"title", "Hope"}, {"lyrics", "One"}});
    ada.create(k_joy, {{"title", "Joy"}, {"lyrics", "Two"}});
    ada.create(k_profile, {{"name", "Sunday"}, {"data", theme_for(k_hope)}});
    ada.create(k_easter, {{"name", "Easter"}});
    ada.create(k_week, {{"name", "Holy week"}, {"parent_id", k_easter.key}});
    ada.create(k_notes, {{"name", "Notes"}, {"folder_id", k_week.key}});
    ada.create(k_album, {{"name", "Album"}});
    ada.create(k_picture, {{"display_name", "A"}});
    ada.create(k_entry);
    ada.send();
}

}  // namespace

TEST_CASE("Whatever mix of snapshots and files a library comes by, it is the same", "[db][sync][joining]")
{
    const int first = test::env_number("SEVENTHSLIDE_SEED", 0);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 15);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        test::Dice dice(static_cast<unsigned>(seed));
        std::vector<test::StateSnapshot> written;
        const auto sent = test::random_history(static_cast<unsigned>(seed), 50, [&](const Computer& computer) {
            if (dice.one_in(8)) {
                written.push_back(snapshot_of(computer.state(), 4000));
            }
        });
        std::vector<FileChanges> all;
        for (const auto& [machine, goes] : sent) {
            for (const auto& go : goes) {
                all.insert(all.end(), go.begin(), go.end());
            }
        }

        Library zoe;
        zoe.who.joined = true;
        const auto holds_all = [&] {
            return std::ranges::all_of(all, [&](const FileChanges& file) {
                return saw(zoe.state->state().absorbed, file.file);
            });
        };
        // The most each computer's files were made with, as she was told: a
        // snapshot says it only of the computers whose files it holds.
        std::map<std::string, sync::FileCounts> built_on;
        const auto told = [&built_on](const std::string& machine, const sync::FileCounts& seen) {
            auto& most = built_on[machine];
            for (const auto& [other, count] : seen) {
                most[other] = std::max(most[other], count);
            }
        };
        while (!holds_all()) {
            std::vector<test::StateSnapshot> snapshots;
            while (!written.empty() && dice.one_in(3)) {
                snapshots.push_back(dice.of(written));
            }
            // The files above what is here, those in the snapshots among them or
            // not.
            auto here = zoe.state->state().absorbed;
            if (dice.one_in(2)) {
                for (const auto& snapshot : snapshots) {
                    for (const auto& [machine, writer] : snapshot.label.files) {
                        here[machine] = std::max(here[machine], writer.count);
                    }
                }
            }
            std::vector<FileChanges> files;
            for (const auto& [machine, goes] : sent) {
                auto more = dice.below(6);
                for (const auto& go : goes) {
                    if (more > 0 && !saw(here, go.front().file)) {
                        files.insert(files.end(), go.begin(), go.end());
                        --more;
                    }
                }
            }
            if (files.empty() && snapshots.empty()) {
                continue;
            }
            zoe.sync(files, snapshots);
            for (const auto& file : files) {
                told(file.file.machine, file.seen);
            }
            for (const auto& snapshot : snapshots) {
                for (const auto& [machine, writer] : snapshot.label.files) {
                    told(machine, writer.built_on);
                }
            }
        }
        CHECK(zoe.stored.empty());
        zoe.check_holds(all);

        // What she writes for others is as any other computer's.
        sync::ReplicatedState whole;
        for (const auto& file : all) {
            join(whole, changes_of(file));
            drop_values_past_rescue(whole);
        }
        const auto hers = zoe.snapshot();
        CHECK(hers.label.parts == snapshot_of(whole).label.parts);
        whole.built_on = built_on;
        CHECK(state_in(hers) == test::as_in_snapshot(whole));
    }
}

TEST_CASE("A computer that comes back to a snapshot is as one that comes back to files, and keeps its work",
          "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    // Zoe's, twice, up to where she went away.
    Library by_files;
    Library by_snapshot;
    for (auto* zoe : {&by_files, &by_snapshot}) {
        zoe->sync(files_of(ada));
    }
    const auto both = [&](const auto& work) {
        work(by_files);
        work(by_snapshot);
    };
    std::size_t sends = 1;

    SECTION("nothing was done")
    {
        ada.write(k_hope, "title", "Hope 2");
        sends = 0;
    }
    SECTION("she changed what no one else did")
    {
        ada.write(k_hope, "title", "Hope 2");
        both([](Library& zoe) { zoe.write(k_joy, {{"title", "Joy 2"}}); });
    }
    SECTION("she and Ada changed one song, and both are kept")
    {
        // Hers counts past Zoe's.
        ada.create(k_grace, {{"title", "Grace"}});
        ada.send();
        ada.write(k_hope, "lyrics", "Ada's");
        both([](Library& zoe) { zoe.write(k_hope, {{"lyrics", "Zoe's"}}); });
        sends = 2;
    }
    SECTION("she deleted what Ada changed")
    {
        ada.write(k_hope, "title", "Hope 2");
        both([](Library& zoe) { zoe.remove(k_hope); });
    }
    SECTION("she changed what Ada deleted")
    {
        ada.remove({k_hope});
        both([](Library& zoe) { zoe.write(k_hope, {{"title", "Hope 2"}}); });
    }
    SECTION("she works on what names a song that Ada deleted")
    {
        ada.remove({k_hope});
        both([](Library& zoe) { zoe.write(k_profile, {{"name", "Sunday 2"}}); });
    }
    SECTION("Ada's new song is named in what she worked on")
    {
        ada.create(k_grace, {{"title", "Grace"}});
        ada.write(k_profile, "data", theme_for(k_grace));
        both([](Library& zoe) { zoe.write(k_profile, {{"name", "Sunday 2"}}); });
    }
    SECTION("she renamed a folder in one that Ada deleted")
    {
        ada.remove({k_easter});
        both([](Library& zoe) { zoe.write(k_week, {{"name", "Passion week"}}); });
    }
    SECTION("she moved a document out of a folder that Ada deleted")
    {
        ada.remove({k_easter});
        both([](Library& zoe) { zoe.write(k_notes, {{"folder_id", nullptr}}); });
    }
    SECTION("Ada moved a document out of a folder that she deleted")
    {
        ada.write(k_notes, "folder_id", nullptr);
        both([](Library& zoe) { zoe.remove(k_easter); });
    }
    SECTION("she filed a picture in an album that Ada deleted")
    {
        ada.remove({k_album});
        both([](Library& zoe) {
            zoe.write({"image_files", "b.png"}, {{"display_name", "B"}});
            zoe.write({"image_folder_items", k_album.key + "/b.png"}, nlohmann::json::object());
        });
    }
    ada.send();

    by_files.sync(files_of(ada));
    by_snapshot.sync({}, {snapshot_of(ada.state())});
    CHECK(by_snapshot.stored == by_files.stored);
    CHECK(by_snapshot.stored.size() == sends);
    CHECK(by_snapshot.state->view() == by_files.state->view());
    by_files.check({&ada});
    by_snapshot.check({&ada});
}

TEST_CASE("A library that holds anything is not made another's", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    Library zoe;
    zoe.who.joined = true;
    test::set_library_uid(zoe.db, uid('9'));
    zoe.write(k_hope, {{"title", "Made here"}, {"lyrics", ""}});
    // No sync of its own before it holds what it joined.
    CHECK_THROWS_AS(zoe.state->begin(zoe.who, {}), std::logic_error);
    CHECK_THROWS_AS(zoe.sync(files_of(ada)), sync::NotEmpty);
    CHECK_THROWS_AS(zoe.sync({}, {snapshot_of(ada.state())}), sync::NotEmpty);
    CHECK(zoe.stored.empty());
    CHECK(zoe.state->state().absorbed.empty());
    CHECK(zoe.row(k_hope)->at("title") == "Made here");
    CHECK_FALSE(zoe.row(k_joy));
    CHECK(db::library_uid(zoe.db) == uid('9'));

    zoe.remove(k_hope);
    zoe.sync(files_of(ada));
    CHECK(db::library_uid(zoe.db) == zoe.library_uid);
    CHECK(zoe.row(k_hope)->at("title") == "Hope");
    zoe.write(k_hope, {{"title", "Zoe's"}});
    zoe.sync();
    REQUIRE(zoe.stored.size() == 1);
    CHECK(zoe.stored.front().records.size() == 1);
    CHECK(zoe.stored.front().seen == ada.state().absorbed);
    zoe.check({&ada});
}

TEST_CASE("A library whose records were all deleted is not made another's", "[db][sync][joining]")
{
    Computer ada("ada");
    ada.create(k_hope, {{"title", "Hope"}, {"lyrics", ""}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.remove(k_hope);
    REQUIRE_FALSE(db::has_records(zoe.db));
    CHECK_THROWS_AS(zoe.state->join_library(uid('9'), arrived(files_of(ada))), sync::NotEmpty);
    zoe.sync();
    REQUIRE(zoe.stored.size() == 1);
    CHECK(zoe.stored.front().deleted);
    zoe.check({&ada});
}

TEST_CASE("A library built anew holds what came and no more", "[db][sync][joining]")
{
    const std::string root(64, 'a');
    Computer ada("ada");
    fill(ada);
    Library zoe;
    zoe.sync(files_of(ada));
    FileChanges bens;
    bens.file = {"ben", 1};
    bens.last = 1;
    bens.counter = 2;
    bens.seen = {{"ada", 1}};
    bens.records[k_grace].created = true;
    bens.records[k_grace].fields["title"].value = "Grace";
    bens.records[k_hope].fields["title"].value = "Ben's";
    bens.records[k_joy].touched = true;
    bens.deleted = {bens.file, bens.seen, 1, 1, {{k_notes, {{{"folder_id", k_week}}, {}}}}};
    bens.media = {{"images/b.png", 12, root, std::nullopt}};
    zoe.sync({bens});
    zoe.write(k_joy, {{"title", "Not sent"}});
    const RecordId unsent{"songs", uid('8')};
    zoe.write(unsent, {{"title", "Made and deleted, neither sent"}, {"lyrics", "One"}});
    zoe.remove(unsent);
    zoe.state->discard_unsent();
    REQUIRE(db::SyncBookkeeping(zoe.db).media_digests().size() == 1);
    REQUIRE(zoe.row(k_grace));
    REQUIRE_FALSE(zoe.row(k_notes));

    // Ben's file counts no more.
    zoe.state->start_from(arrived(files_of(ada)));
    CHECK_FALSE(zoe.row(k_grace));
    CHECK(zoe.row(k_notes));
    CHECK(zoe.row(k_hope)->at("title") == "Hope");
    CHECK(zoe.row(k_joy)->at("title") == "Joy");
    CHECK(db::SyncBookkeeping(zoe.db).media_digests().empty());
    CHECK(db::marked_records(zoe.db).empty());
    CHECK(sync::StateStorage(zoe.db).stamps().size() == 1);
    CHECK(zoe.stored.empty());
    // Who sends is said as a sync begins.
    CHECK_THROWS_AS(zoe.state->take({}, 0), std::logic_error);

    // What is done from here on is sent.
    zoe.write(k_joy, {{"title", "Joy 2"}});
    zoe.sync();
    REQUIRE(zoe.stored.size() == 1);
    CHECK(zoe.stored.front().records.size() == 1);
    CHECK(zoe.row(k_joy)->at("title") == "Joy 2");
    zoe.check({&ada});
}

TEST_CASE("A library built anew has the verses that came", "[db][sync][joining]")
{
    const RecordId bible{"bibles", uid('b')};
    const auto verses = [](const char* text) {
        return nlohmann::json{{"columns", {"book", "chapter", "verse_num", "text"}},
                              {"rows", nlohmann::json::array({nlohmann::json::array({"John", 11, 35, text})})}};
    };
    const bool by_snapshot = GENERATE(false, true);
    Computer ada("ada");
    ada.create(bible, {{"name", "KJV"}, {"verses", verses("Jesus wept.")}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.db.exec("UPDATE verses SET text = 'Changed'");
    zoe.state->start_from(by_snapshot ? arrived({}, {snapshot_of(ada.state())}) : arrived(files_of(ada)));
    CHECK(zoe.db.query_int("SELECT COUNT(*) FROM verses WHERE text = 'Jesus wept.'") == 1);
    CHECK(zoe.db.query_int("SELECT COUNT(*) FROM verses") == 1);
    zoe.check({&ada});
}

TEST_CASE("A library that cannot be built anew stays as it was", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    const auto older = arrived(files_of(ada));
    ada.write(k_hope, "title", "Hope 2");
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.write(k_joy, {{"title", "Joy 2"}});
    // Its last step.
    zoe.db.exec("CREATE TRIGGER disk_full BEFORE DELETE ON sync_outbox BEGIN SELECT RAISE(ABORT, 'full'); END");
    CHECK_THROWS_AS(zoe.state->start_from(older), db::DatabaseError);
    zoe.db.exec("DROP TRIGGER disk_full");
    CHECK(zoe.state->state().absorbed == ada.state().absorbed);
    CHECK(zoe.row(k_hope)->at("title") == "Hope 2");
    zoe.sync();
    REQUIRE(zoe.stored.size() == 1);
    CHECK(zoe.written(k_joy, "title") == nlohmann::json::array({"Joy 2"}));
    zoe.check({&ada});
}

TEST_CASE("Nothing is folded in without the stamp of each computer's last file", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    ada.write(k_hope, "title", "Hope 2");
    ada.send();
    auto files = files_of(ada);
    REQUIRE(files.size() == 2);
    auto one = arrived({files[0]});
    SECTION("none came")
    {
        one.stamps.clear();
    }
    SECTION("one came of a file that did not")
    {
        one.stamps = arrived({files[1]}).stamps;
    }
    Library zoe;
    zoe.state->begin(zoe.who, {});
    CHECK_THROWS_AS(zoe.state->take(one, 0), std::logic_error);
    CHECK_THROWS_AS(zoe.state->start_from(one), std::logic_error);
    CHECK(zoe.state->state().absorbed.empty());
    zoe.sync(files);
    zoe.check({&ada});

    // One that was to join stays the new, empty library it was.
    Library ben;
    ben.who.joined = true;
    test::set_library_uid(ben.db, uid('9'));
    CHECK_THROWS_AS(ben.state->join_library(ben.library_uid, one), std::logic_error);
    CHECK(db::library_uid(ben.db) == uid('9'));
    CHECK(ben.state->state().absorbed.empty());
    CHECK_FALSE(db::has_records(ben.db));
    ben.sync(files);
    ben.check({&ada});
}

TEST_CASE("No library starts from nothing", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    Library zoe;
    zoe.sync(files_of(ada));
    CHECK_THROWS_AS(zoe.state->start_from({}), std::logic_error);
    zoe.check({&ada});
}

TEST_CASE("A snapshot with nothing new changes no row", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    const auto older = snapshot_of(ada.state());
    ada.write(k_hope, "title", "Hope 2");
    ada.remove({k_joy});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.state->begin(zoe.who, {});
    // Nor is any record kept again.
    zoe.db.exec("CREATE TRIGGER kept BEFORE INSERT ON state_records BEGIN SELECT RAISE(ABORT, 'kept'); END");
    CHECK(zoe.state->take(arrived({}, {snapshot_of(ada.state())}), 0).written.empty());
    zoe.db.exec("DROP TRIGGER kept");
    // An older one says of some records what they were.
    CHECK(zoe.state->take(arrived({}, {older}), 0).written.empty());
    zoe.check({&ada});
}

TEST_CASE("What was sent in one go is folded in whole, though a snapshot holds its first file", "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    Library zoe;
    zoe.sync(files_of(ada));
    auto part = ada.state();
    ada.remove({k_easter});
    ada.send(true);
    const auto files = files_of(ada);
    REQUIRE(files.size() == 3);
    join(part, changes_of(files[1]));

    zoe.sync({}, {snapshot_of(part)});
    CHECK(zoe.row(k_easter));
    zoe.state->begin(zoe.who, {});
    zoe.state->take(arrived({files[1], files[2]}), 0);
    CHECK_FALSE(zoe.row(k_easter));
    zoe.check({&ada});
}

TEST_CASE("A library put back from an older copy sends nothing until it holds all its computer sent",
          "[db][sync][joining]")
{
    Computer ada("ada");
    fill(ada);
    Library zoe;
    Library put_back;
    for (auto* library : {&zoe, &put_back}) {
        library->sync(files_of(ada));
        library->write(k_hope, {{"title", "First"}});
        library->sync();
    }
    zoe.write(k_hope, {{"title", "Second"}});
    zoe.sync();
    zoe.write(k_hope, {{"title", "Third"}});
    zoe.sync();
    REQUIRE(zoe.stored.size() == 3);
    const auto others = zoe.snapshot();
    put_back.write(k_joy, {{"title", "Not sent"}});

    SECTION("as its store tells")
    {
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, {.sent = 3}), sync::PutBack);
        CHECK_THROWS_AS(put_back.state->take({}, 0), std::logic_error);
        // The second comes, and the third does not.
        put_back.stored.push_back(zoe.stored[1]);
        auto own = put_back.own();
        own.sent = 3;
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, own), sync::PutBack);
        CHECK(put_back.stored.size() == 2);
        CHECK(put_back.state->state().absorbed.at("zoe") == 1);
        put_back.stored.push_back(zoe.stored[2]);
        put_back.sync();
        REQUIRE(put_back.stored.size() == 4);
        CHECK(put_back.stored.back().file.sequence == 4);
        CHECK(put_back.written(k_joy, "title") == nlohmann::json::array({"Not sent"}));
        CHECK(put_back.row(k_hope)->at("title") == "Third");
        put_back.check({&ada});
    }
    SECTION("and none is folded in past one that is not there")
    {
        const sync::OwnFiles third{{zoe.stored[2]}, test::stamp_of(zoe.stored[2].file), 3};
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, third), std::logic_error);
        put_back.who.edits = false;
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, third), std::logic_error);
        // Nor what was sent in one go without its last.
        auto begun = zoe.stored[1];
        begun.last = 3;
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, {{begun}, test::stamp_of(begun.file), 3}),
                        std::logic_error);
        CHECK(put_back.state->state().absorbed.at("zoe") == 1);
        CHECK(put_back.row(k_joy)->at("title") == "Not sent");
    }
    SECTION("but one built anew from the others does not wait for them")
    {
        CHECK_THROWS_AS(put_back.state->begin(put_back.who, {.sent = 3}), sync::PutBack);
        put_back.state->start_from(arrived({}, {others}));
        CHECK(put_back.row(k_joy)->at("title") == "Joy");
        put_back.stored = zoe.stored;
        put_back.write(k_joy, {{"title", "Joy 2"}});
        put_back.sync();
        REQUIRE(put_back.stored.size() == 4);
        CHECK(put_back.stored.back().file.sequence == 4);
        put_back.check({&ada});
    }
    SECTION("as one that is joined counts more")
    {
        put_back.state->begin(put_back.who, {});
        CHECK_THROWS_AS(put_back.state->take(arrived({}, {others}), 0), sync::PutBack);
        CHECK(put_back.stored.size() == 1);
        CHECK(put_back.row(k_joy)->at("title") == "Not sent");
    }
    SECTION("but one that sends nothing joins it")
    {
        put_back.who.edits = false;
        put_back.state->begin(put_back.who, {.sent = 3});
        put_back.state->take(arrived({}, {others}), 0);
        CHECK(put_back.state->state().absorbed == zoe.state->state().absorbed);
        CHECK(put_back.row(k_hope)->at("title") == "Third");
        CHECK(put_back.row(k_joy)->at("title") == "Joy");
    }
}

TEST_CASE("No snapshot is written that others refuse", "[db][sync][joining]")
{
    Library zoe;
    FileChanges own;
    own.file = {"zoe", 1};
    own.last = 1;
    own.counter = sync::most_counter(1) + 1;
    own.records[k_grace].created = true;
    own.records[k_grace].fields["title"].value = "Grace";
    zoe.stored.push_back(own);
    CHECK_THROWS_AS(zoe.state->write_snapshot({}, test::snapshot_key(), {}), std::logic_error);
    zoe.state->begin(zoe.who, zoe.own());
    int parts = 0;
    const auto count_part = [&parts](const sync::SnapshotPartRef&, std::string_view) { ++parts; };
    const sync::FileOrigin origin{zoe.library_uid, "", "2026-12-25T10:00:00Z"};
    CHECK_THROWS_AS(zoe.state->write_snapshot(origin, test::snapshot_key(), count_part), sync::RefusedFile);
    CHECK(parts == 0);
    // With another's file here it counts no further than it may.
    Computer ada("ada");
    fill(ada);
    zoe.sync(files_of(ada));
    CHECK(zoe.snapshot().label.counter == own.counter);
}
