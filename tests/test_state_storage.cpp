// The replicated state kept in a library's database (sync/state_storage.hpp).

#include "change_samples.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"
#include "whole_state.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/state_storage.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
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
        auto db = test::state_library();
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

TEST_CASE("What contradicts the state kept is kept as it joins, and read again so", "[db][sync][storage]")
{
    for (unsigned seed = 0; seed < 20; ++seed) {
        CAPTURE(seed);
        test::ChangeSamples samples(seed);
        samples.uids = 3;
        samples.machines = {"ada", "ben", "cam"};
        auto db = test::state_library();
        StateStorage storage(db);
        ReplicatedState whole;
        for (int state = 0; state < 3; ++state) {
            // The same files' numbers, and each time something else in them.
            ReplicatedState another;
            for (const auto* machine : {"ada", "ben"}) {
                std::int64_t next = 1;
                for (auto goes = 1 + samples.below(3); goes > 0; --goes) {
                    for (const auto& file : samples.capture({machine, next})) {
                        join(another, changes_of(file));
                        next = file.file.sequence + 1;
                    }
                }
            }
            // As read, with only the contexts asked for.
            auto held = storage.load();
            storage.fold(held, another);
            join(whole, another);
            drop_values_past_rescue(whole);
            check_same(storage, storage.load(), whole);
            check_same(storage, std::move(held), whole);
        }
        test::check_whole(whole);
    }
}

TEST_CASE("What a snapshot says that is kept is left out of it, and nothing else", "[db][sync][storage]")
{
    for (unsigned seed = 0; seed < 20; ++seed) {
        CAPTURE(seed);
        auto db = test::state_library();
        StateStorage storage(db);
        test::ChangeSamples samples(seed);
        samples.uids = 3;
        samples.machines = {"ada", "ben", "cam"};
        // Ada's first files, and more; the others are as different as can be.
        ReplicatedState older;
        std::int64_t next = 1;
        const auto adas = [&](ReplicatedState into) {
            for (const auto& file : samples.capture({"ada", next})) {
                join(into, changes_of(file));
                next = file.file.sequence + 1;
            }
            drop_values_past_rescue(into);
            return into;
        };
        older = adas(adas(std::move(older)));
        const auto newer = adas(older);
        ReplicatedState another;
        for (const auto& file : samples.capture({"ada", 1})) {
            join(another, changes_of(file));
        }

        auto held = storage.load();
        storage.fold(held, older);
        held = storage.load();
        const auto left_of = [&](ReplicatedState snapshot) {
            storage.leave_out_known(held, snapshot);
            return snapshot;
        };
        const auto nothing = left_of(older);
        CHECK(nothing.records.empty());
        CHECK(nothing.values.empty());
        CHECK(nothing.deletes.empty());
        CHECK(nothing.contexts.empty());
        CHECK(nothing.contents.empty());
        CHECK(nothing.absorbed == older.absorbed);
        for (const auto* snapshot : {&newer, &std::as_const(another)}) {
            auto whole = older;
            join(whole, *snapshot);
            auto by_less = older;
            join(by_less, left_of(*snapshot));
            CHECK(by_less == whole);
        }
    }
}

TEST_CASE("A delete or a value of a snapshot's stays in it unless it is kept just so", "[db][sync][storage]")
{
    const RecordId song{"songs", uid('1')};
    auto db = test::state_library();
    StateStorage storage(db);
    auto held = storage.load();
    Computer ada("ada");

    SECTION("a delete of which one file of two is here, with all it names")
    {
        const RecordId second{"songs", uid('2')};
        ada.create(song, {{"title", "Hope"}});
        ada.create(second, {{"title", "Joy"}});
        ada.send();
        ada.remove({song, second});
        ada.send(true);
        REQUIRE(ada.sent().back().size() == 2);
        storage.fold(held, changes_of(ada.sent().front().front()));
        storage.fold(held, changes_of(ada.sent().back().front()));
        REQUIRE(held.records.at(song) == ada.state().records.at(song));

        auto snapshot = ada.state();
        storage.leave_out_known(held, snapshot);
        CHECK(snapshot.deletes == ada.state().deletes);
        CHECK(snapshot.records.contains(song));
        CHECK(snapshot.records.contains(second));
    }
    SECTION("another value in the same file")
    {
        ada.create(song, {{"title", "Hope"}});
        ada.send();
        storage.fold(held, changes_of(ada.sent().front().front()));
        Computer copy("ada");
        copy.create(song, {{"title", "Joy"}});
        copy.send();
        REQUIRE(held.records.at(song) == copy.state().records.at(song));

        auto snapshot = copy.state();
        storage.leave_out_known(held, snapshot);
        CHECK(snapshot.records.contains(song));
        CHECK(snapshot.values.at(song).fields.at("title").value == "Joy");
    }
}

TEST_CASE("A state put in place of another is kept alone", "[db][sync][storage]")
{
    test::ChangeSamples samples(1);
    samples.machines = {"ada", "ben"};
    const auto of = [&](const std::string& machine) {
        ReplicatedState out;
        std::int64_t next = 1;
        for (int goes = 0; goes < 5; ++goes) {
            for (const auto& file : samples.capture({machine, next})) {
                join(out, changes_of(file));
                next = file.file.sequence + 1;
            }
        }
        drop_values_past_rescue(out);
        return out;
    };
    auto db = test::state_library();
    StateStorage storage(db);
    auto held = storage.load();
    storage.fold(held, of("ada"));
    storage.keep_stamps({{{"ada", 5}, {"a", "a"}}});
    const auto whole = of("ben");
    auto state = whole;
    storage.replace(state);
    CHECK(state.contents.empty());
    check_same(storage, state, whole);
    check_same(storage, storage.load(), whole);
    CHECK(storage.stamps().empty());
    CHECK(db.query_int("SELECT COUNT(*) FROM state_contents") == static_cast<int>(whole.contents.size()));
    CHECK(db.query_int("SELECT COUNT(*) FROM state_contexts") == static_cast<int>(whole.contexts.size()));
}

TEST_CASE("The stamp kept is of a computer's last file, the least of two", "[db][sync][storage]")
{
    auto db = test::state_library();
    StateStorage storage(db);
    const auto keeps = [&](const sync::FileId& file, const sync::Stamp& stamp, const sync::Stamps& then) {
        storage.keep_stamps({{file, stamp}});
        CHECK(storage.stamps() == then);
    };
    keeps({"ada", 2}, {"5", "5"}, {{{"ada", 2}, {"5", "5"}}});
    keeps({"ada", 1}, {"1", "1"}, {{{"ada", 2}, {"5", "5"}}});
    keeps({"ada", 2}, {"6", "1"}, {{{"ada", 2}, {"5", "5"}}});
    keeps({"ada", 2}, {"5", "4"}, {{{"ada", 2}, {"5", "4"}}});
    keeps({"ada", 2}, {"4", "9"}, {{{"ada", 2}, {"4", "9"}}});
    keeps({"ada", 3}, {"9", "9"}, {{{"ada", 3}, {"9", "9"}}});
    keeps({"ben", 1}, {"1", "1"}, {{{"ada", 3}, {"9", "9"}}, {{"ben", 1}, {"1", "1"}}});
}

TEST_CASE("Another's older change to a record not read keeps the later one", "[db][sync][storage]")
{
    const RecordId song{"songs", uid('1')};
    auto db = test::state_library();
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
    auto db = test::state_library();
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
    auto db = test::state_library();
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
    auto db = test::state_library();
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
    auto db = test::state_library();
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
    auto db = test::state_library();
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
    auto db = test::state_library();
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
