// The replicated state kept in a library's database (sync/state_storage.hpp).

#include "db_test_helpers.hpp"
#include "sync_history_helpers.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/state_storage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::RecordId;
using sync::ReplicatedState;
using sync::StateStorage;
using test::Computer;
using test::uid;

namespace {

/// A library with the state's tables.
db::Database library()
{
    auto db = test::memory_library();
    db.exec(R"SQL(
CREATE TABLE state_computers (
    machine_id TEXT PRIMARY KEY,
    absorbed INTEGER NOT NULL,
    built_on TEXT NOT NULL
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_records (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    record_state TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
) WITHOUT ROWID
)SQL");
    // Rows of any size, a document among them: a table with rowids keeps them
    // out of the index they are found by.
    db.exec(R"SQL(
CREATE TABLE state_values (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    held TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
)
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_names (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    named_table TEXT NOT NULL,
    named_key TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key, named_table, named_key)
) WITHOUT ROWID
)SQL");
    db.exec("CREATE INDEX idx_state_names_named ON state_names(named_table, named_key)");
    db.exec(R"SQL(
CREATE TABLE state_delete_parts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    part INTEGER NOT NULL,
    parts INTEGER NOT NULL,
    seen TEXT NOT NULL,
    file_sequence INTEGER NOT NULL,
    records TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence, part)
)
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_contexts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    seen TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence)
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_contents (
    fingerprint TEXT PRIMARY KEY,
    content TEXT NOT NULL
)
)SQL");
    return db;
}

std::set<RecordId> all_of(const ReplicatedState& state)
{
    std::set<RecordId> out;
    for (const auto& [id, record] : state.records) {
        out.insert(id);
    }
    return out;
}

/// ``kept`` reads as ``whole`` does: what is kept of it, less the contexts no
/// rule asks for and the media.
void check_same(StateStorage& storage, ReplicatedState kept, const ReplicatedState& whole)
{
    storage.load_values(kept, all_of(kept));
    CHECK(kept.absorbed == whole.absorbed);
    CHECK(kept.greatest_counter == whole.greatest_counter);
    CHECK(kept.built_on == whole.built_on);
    CHECK(kept.records == whole.records);
    CHECK(kept.values == whole.values);
    CHECK(kept.deletes == whole.deletes);
    CHECK(view_of(kept) == view_of(whole));
    for (const auto& [file, seen] : kept.contexts) {
        CHECK(whole.contexts.at(file) == seen);
    }
    for (const auto& [fingerprint, content] : whole.contents) {
        CHECK(storage.content(fingerprint) == content);
    }
}

}  // namespace

TEST_CASE("A state folded file by file is kept whole, and read again as it was", "[db][sync][storage]")
{
    for (unsigned seed = 0; seed < 20; ++seed) {
        CAPTURE(seed);
        const auto sent = test::random_history(seed, 40, [](const Computer&) {});
        auto db = library();
        StateStorage storage(db);
        test::Dice dice(seed);
        ReplicatedState whole;
        auto held = storage.load();
        test::in_mixed_order(sent, dice, [&](const std::vector<FileChanges>& files) {
            db::Transaction together(db);
            for (const auto& file : files) {
                storage.fold(held, changes_of(file));
                join(whole, changes_of(file));
                drop_values_past_rescue(whole);
            }
            together.commit();
            CHECK(view_of(held) == view_of(whole));
            // As the next sync does.
            if (dice.one_in(4)) {
                held = storage.load();
            }
        });
        check_same(storage, storage.load(), whole);
    }
}

TEST_CASE("Another's older change to a record not read keeps the later one", "[db][sync][storage]")
{
    const RecordId song{"songs", uid('1')};
    auto db = library();
    StateStorage storage(db);
    Computer ada("ada");
    Computer ben("ben");
    ada.create(song, {{"title", "Hope"}});
    ada.send();
    ben.take(ada);
    ben.write(song, "title", "Hope 2");
    ben.send();
    ada.create({"songs", uid('2')}, {{"title", "Joy"}});
    ada.send();
    ada.write(song, "title", "Hope 3");
    ada.send();
    auto state = storage.load();
    for (const auto& files : ada.sent()) {
        storage.fold(state, changes_of(files.front()));
    }

    auto later = storage.load();
    CHECK(later.values.empty());
    storage.fold(later, changes_of(ben.sent().front().front()));
    ada.take(ben);
    check_same(storage, storage.load(), ada.state());
    CHECK(ada.state().values.at(song).fields.at("title").value == "Hope 3");
}

TEST_CASE("What names a record is found, with the record here or not", "[db][sync][storage]")
{
    const RecordId song{"songs", uid('1')};
    const RecordId profile{"style_profiles", uid('1')};
    const RecordId active{"app_settings", "active_profile_id"};
    const auto themes = [](const json& songs) { return json{{"songs", songs}}.dump(); };
    auto db = library();
    StateStorage storage(db);
    auto state = storage.load();
    Computer ada("ada");
    const auto fold = [&] { storage.fold(state, changes_of(ada.sent().back().front())); };
    ada.create(profile, {{"data", themes({{song.key, {{"main", "t1"}}}})}});
    ada.create(active, {{"value", json(profile.key).dump()}});
    ada.send();
    fold();
    CHECK(storage.named_by({song}) == std::set<RecordId>{profile});
    CHECK(storage.named_by({profile, song}) == std::set<RecordId>{active, profile});
    CHECK(storage.named_by({active}).empty());

    ada.write(profile, "data", themes(json::object()));
    ada.send();
    fold();
    CHECK(storage.named_by({song}).empty());
}

TEST_CASE("A Send whose delete comes in two files is kept empty once both are here", "[db][sync][storage]")
{
    const RecordId send{"signage_sends", uid('1')};
    Computer ada("ada");
    ada.create(send, {{"send", "sealed"}, {"edition", "{}"}});
    ada.create({"songs", uid('1')}, {{"title", "Hope"}});
    ada.send();
    ada.remove({send, {"songs", uid('1')}});
    ada.send(true);
    // The Send is in the first of the two: the other says it is gone for good.
    REQUIRE(ada.sent().back().size() == 2);
    REQUIRE(ada.sent().back().front().deleted->records.contains(send));
    auto db = library();
    StateStorage storage(db);
    for (const auto& capture : ada.sent()) {
        // Read again for each, as each sync does.
        auto state = storage.load();
        db::Transaction together(db);
        for (const auto& file : capture) {
            storage.fold(state, changes_of(file));
        }
        together.commit();
    }
    check_same(storage, storage.load(), ada.state());
    CHECK(ada.state().values.at(send) == sync::RecordValues{});
}

TEST_CASE("A record deleted is kept so without reading its values", "[db][sync][storage]")
{
    const RecordId song{"songs", uid('1')};
    Computer ada("ada");
    ada.create(song, {{"title", "Hope"}});
    ada.send();
    ada.remove({song});
    ada.send();
    auto db = library();
    StateStorage storage(db);
    auto state = storage.load();
    storage.fold(state, changes_of(ada.sent().front().front()));
    state = storage.load();
    storage.fold(state, changes_of(ada.sent().back().front()));
    CHECK(state.values.empty());
    check_same(storage, storage.load(), ada.state());
}

TEST_CASE("A fold that fails keeps nothing of it, and goes in again", "[db][sync][storage]")
{
    Computer ada("ada");
    ada.create({"songs", uid('1')}, {{"title", "Hope"}});
    ada.send();
    ada.create({"songs", uid('2')}, {{"title", "Joy"}});
    ada.send();
    auto db = library();
    StateStorage storage(db);
    auto state = storage.load();
    storage.fold(state, changes_of(ada.sent().front().front()));
    const auto before = storage.load();

    const auto second = changes_of(ada.sent().back().front());
    db.exec("CREATE TRIGGER disk_full BEFORE INSERT ON state_contexts BEGIN SELECT RAISE(ABORT, 'full'); END");
    CHECK_THROWS_AS(storage.fold(state, second), db::DatabaseError);
    db.exec("DROP TRIGGER disk_full");
    state = storage.load();
    CHECK(state == before);
    storage.fold(state, second);
    check_same(storage, storage.load(), ada.state());
}

TEST_CASE("A Bible's verses are kept once, apart from the state", "[db][sync][storage]")
{
    const json verses = {{"columns", {"book"}}, {"rows", json::array({json::array({"Genesis"})})}};
    Computer ada("ada");
    ada.create({"bibles", uid('1')}, {{"name", "KJV"}, {"verses", verses}});
    ada.create({"bibles", uid('2')}, {{"name", "KJV again"}, {"verses", verses}});
    ada.send();
    auto db = library();
    StateStorage storage(db);
    auto state = storage.load();
    storage.fold(state, changes_of(ada.sent().front().front()));
    CHECK(state.contents.empty());
    CHECK(db.query_int("SELECT COUNT(*) FROM state_contents") == 1);
    const auto& fingerprint = state.values.at({"bibles", uid('1')}).fields.at("verses").value;
    CHECK(storage.content(fingerprint.get<std::string>()) == verses.dump());
    CHECK_THROWS_AS(storage.content("none"), std::out_of_range);
}

TEST_CASE("Only the contexts the rules ask for are read", "[db][sync][storage]")
{
    const RecordId one{"freeform_items", uid('1')};
    const RecordId two{"freeform_items", uid('2')};
    Computer ada("ada");
    ada.create(one, {{"folder_id", nullptr}});
    ada.send();
    ada.create(two, {{"folder_id", nullptr}});
    ada.send();
    ada.remove({two});
    ada.send();
    auto db = library();
    StateStorage storage(db);
    auto state = storage.load();
    for (const auto& files : ada.sent()) {
        storage.fold(state, changes_of(files.front()));
    }
    const auto read = storage.load();
    CHECK(read.contexts.size() == 1);
    CHECK(read.contexts.contains({"ada", 2}));
    CHECK(view_of(read) == ada.view());
}
