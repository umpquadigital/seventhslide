// One sync of a library (sync/library_state.hpp): what it leaves in the state,
// the rows and the files sent, whatever step a crash or a commit that fails
// stops it at, and the copies it makes (sync/copies.hpp).

#include "record_writes.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"
#include "synced_library.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/state_tables.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/projection_writer.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::FileId;
using sync::RecordId;
using test::Computer;
using test::files_of;
using test::Library;
using test::Stop;
using test::uid;

namespace {

RecordId song(char letter)
{
    return {"songs", uid(letter)};
}
RecordId folder(char letter)
{
    return {"freeform_folders", uid(letter)};
}
RecordId document(char letter)
{
    return {"freeform_items", uid(letter)};
}

const RecordId k_profile{"style_profiles", uid('f')};

/// A style profile's data, with a theme for ``id``, and ``text``.
json theme_for(const RecordId& id, const std::string& text)
{
    return json{{"songs", {{id.key, {{"main", "t1"}}}}}, {"note", text}}.dump();
}

/// The uids of ``table``'s records here, but ``but``.
std::set<std::string> others_in(db::Database& db, const RecordId& but)
{
    std::set<std::string> out;
    for (auto& key : db::record_keys(db, but.table)) {
        if (key != but.key) {
            out.insert(std::move(key));
        }
    }
    return out;
}

bool stored_by(Stop why)
{
    return why != Stop::BeforeStored;
}

Stop any_stop()
{
    return GENERATE(Stop::BeforeStored, Stop::AfterStored, Stop::Commit);
}

}  // namespace

TEST_CASE("An edit is sent once, and what was edited since, whatever a sync was stopped by", "[db][sync][state]")
{
    const auto why = any_stop();
    Computer ada("ada");
    ada.create(song('1'), {{"title", "0"}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.write(song('1'), {{"title", "A"}});
    zoe.sync_stopped(why);
    CHECK(zoe.row(song('1'))->at("title") == "A");

    json sent = stored_by(why) ? json::array({"A"}) : json::array();
    SECTION("nothing since")
    {
        sent = json::array({"A"});
    }
    SECTION("edited since")
    {
        zoe.write(song('1'), {{"title", "B"}});
        sent.push_back("B");
    }
    SECTION("changed back")
    {
        zoe.write(song('1'), {{"title", "0"}});
        if (stored_by(why)) {
            sent.push_back("0");
        }
    }
    SECTION("stopped again")
    {
        zoe.write(song('1'), {{"title", "B"}});
        zoe.sync_stopped(why);
        zoe.write(song('1'), {{"title", "C"}});
        if (stored_by(why)) {
            sent.push_back("B");
        }
        sent.push_back("C");
    }
    zoe.sync();
    CHECK(zoe.written(song('1'), "title") == sent);
    CHECK(zoe.row(song('1'))->at("title") == (sent.empty() ? "0" : sent.back()));
    zoe.check({&ada});
}

TEST_CASE("A sync may stop as it goes on with one that stopped, or right after", "[db][sync][state]")
{
    Computer ada("ada");
    for (const char letter : {'1', '2', '3'}) {
        ada.create(song(letter), {{"title", "0"}});
    }
    ada.send();
    // A file to each record.
    Library zoe(test::state_library(), 1);
    zoe.sync(files_of(ada));
    for (const char letter : {'1', '2', '3'}) {
        zoe.write(song(letter), {{"title", "A"}});
    }
    zoe.stored_first = 1;
    zoe.sync_stopped(Stop::AfterStored);

    SECTION("as it ends what was sent in part")
    {
        zoe.stored_first = GENERATE(0, 1, 2);
        const auto why = GENERATE(Stop::AfterStored, Stop::Commit);
        zoe.stop = why;
        CHECK_THROWS(zoe.state->begin(zoe.who, zoe.own()));
        zoe.stop.reset();
        CHECK_THROWS_AS(zoe.state->take({}, 0), std::logic_error);
        zoe.write(song('1'), {{"title", "B"}});
        zoe.sync();
        CHECK(zoe.written(song('1'), "title") == json::array({"A", "B"}));
    }
    SECTION("before it sends the rest")
    {
        zoe.state->begin(zoe.who, zoe.own());
        CHECK(zoe.stored.size() == 3);
        if (GENERATE(false, true)) {
            zoe.start();
        }
        zoe.write(song('1'), {{"title", "B"}});
        zoe.sync();
        CHECK(zoe.written(song('1'), "title") == json::array({"A", "B"}));
    }
    for (std::size_t i = 0; i < zoe.stored.size(); ++i) {
        CHECK(zoe.stored[i].file.sequence == static_cast<std::int64_t>(i) + 1);
    }
    CHECK(zoe.written(song('2'), "title") == json::array({"A"}));
    CHECK(zoe.written(song('3'), "title") == json::array({"A"}));
    zoe.check({&ada});
}

TEST_CASE("A record made before a sync was stopped goes on as its user has it", "[db][sync][state]")
{
    const auto why = any_stop();
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "One"}});
    ada.create(folder('2'), {{"name", "Two"}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.write(document('1'), {{"name", "New"}, {"folder_id", uid('1')}});
    zoe.sync_stopped(why);

    SECTION("deleted since")
    {
        zoe.remove(document('1'));
        zoe.sync();
        CHECK_FALSE(zoe.row(document('1')));
        // Of one never sent there is nothing to say.
        CHECK(zoe.stored.size() == (stored_by(why) ? 2 : 0));
    }
    SECTION("moved since")
    {
        zoe.write(document('1'), {{"folder_id", uid('2')}});
        zoe.sync();
        CHECK(zoe.row(document('1'))->at("folder_id") == uid('2'));
        if (stored_by(why)) {
            CHECK_FALSE(zoe.stored.back().records.at(document('1')).created);
            CHECK(zoe.stored.back().records.at(document('1')).fields.size() == 1);
            CHECK(zoe.stored.back().records.at(folder('2')).touched);
        }
    }
    zoe.check({&ada});
}

TEST_CASE("A record deleted before a sync was stopped stays gone, and one added back is a new one", "[db][sync][state]")
{
    const auto why = any_stop();
    const RecordId font{"font_files", "lato.ttf"};
    const std::map<std::string, json> lato{{"display_name", "Lato"}, {"family", "Lato"}, {"style", "Regular"}};
    Computer ada("ada");
    ada.create(font, lato);
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.remove(font);
    zoe.sync_stopped(why);

    SECTION("it stays gone")
    {
        zoe.sync();
        CHECK_FALSE(zoe.row(font));
        CHECK(zoe.stored.size() == 1);
    }
    SECTION("added back")
    {
        zoe.write(font, lato);
        zoe.sync();
        CHECK(zoe.row(font));
        CHECK(zoe.stored.size() == (stored_by(why) ? 2 : 0));
        if (stored_by(why)) {
            CHECK(zoe.stored.back().records.at(font).created);
        }
    }
    zoe.check({&ada});
}

TEST_CASE("A name not shown stays in what is sent after a sync was stopped", "[db][sync][state]")
{
    const auto why = any_stop();
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.create(k_profile, {{"name", "Default"}, {"data", theme_for(song('1'), "0")}});
    ada.send();
    ada.remove({song('1')});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    const auto edit = [&zoe](const std::string& text) {
        auto data = json::parse(zoe.row(k_profile)->at("data").get<std::string>());
        REQUIRE_FALSE(data.value("songs", json::object()).contains(uid('1')));
        data["note"] = text;
        zoe.write(k_profile, {{"data", data.dump()}});
    };
    edit("A");
    zoe.sync_stopped(why);

    std::size_t sent = 1;
    SECTION("nothing since") {}
    SECTION("edited since")
    {
        edit("B");
        sent = stored_by(why) ? 2 : 1;
    }
    zoe.sync();
    const auto written = zoe.written(k_profile, "data");
    REQUIRE(written.size() == sent);
    for (const auto& data : written) {
        CHECK(json::parse(data.get<std::string>()).at("songs").contains(uid('1')));
    }
    zoe.check({&ada});
}

TEST_CASE("What the work sent hides goes when the sync goes on, unless it was edited since", "[db][sync][state]")
{
    const auto why = any_stop();
    Computer ada("ada");
    Computer ben("ben");
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "One"}});
    ada.create(k_profile, {{"name", "Default"}, {"data", theme_for(song('1'), "0")}});
    ada.send();
    ben.take(ada);
    ada.remove({song('1'), k_profile});
    ada.send();
    ben.write(k_profile, "name", "Mine");
    ben.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.sync(files_of(ben));
    // The edit brought the profile back, and the profile its song.
    REQUIRE(zoe.row(song('1')));

    zoe.remove(k_profile);
    zoe.sync_stopped(why);
    SECTION("not edited")
    {
        zoe.sync();
        CHECK_FALSE(zoe.row(song('1')));
        CHECK(zoe.stored.size() == 1);
    }
    SECTION("edited since")
    {
        zoe.write(song('1'), {{"title", "Hope 2"}});
        zoe.sync();
        REQUIRE(zoe.row(song('1')));
        CHECK(zoe.row(song('1'))->at("title") == "Hope 2");
        // No field its user left alone is sent again.
        CHECK(zoe.written(song('1'), "title") == json::array({"Hope 2"}));
        CHECK(zoe.written(song('1'), "lyrics").empty());
    }
    SECTION("edited since, and stopped again before that was stored")
    {
        zoe.write(song('1'), {{"title", "Hope 2"}});
        zoe.sync_stopped(Stop::BeforeStored);
        zoe.sync();
        CHECK(zoe.row(song('1'))->at("title") == "Hope 2");
        CHECK(zoe.written(song('1'), "lyrics").empty());
    }
    SECTION("edited since, stopped again before that was stored, and changed back")
    {
        zoe.write(song('1'), {{"title", "Hope 2"}});
        zoe.sync_stopped(Stop::BeforeStored);
        zoe.write(song('1'), {{"title", "Hope"}});
        zoe.sync();
        CHECK_FALSE(zoe.row(song('1')));
    }
    SECTION("edited since, and changed back")
    {
        zoe.write(song('1'), {{"title", "Hope 2"}});
        zoe.write(song('1'), {{"title", "Hope"}});
        zoe.sync();
        CHECK_FALSE(zoe.row(song('1')));
    }
    zoe.check({&ada, &ben});
}

TEST_CASE("An edit of a record that the work sent hides makes no new one, though the edits were sent in part",
          "[db][sync][state]")
{
    Computer ada("ada");
    Computer ben("ben");
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "One"}});
    ada.create(song('2'), {{"title", "Joy"}, {"lyrics", "One"}});
    const json themes{{uid('1'), {{"main", "t1"}}}, {uid('2'), {{"main", "t1"}}}};
    ada.create(k_profile, {{"name", "Default"}, {"data", json{{"songs", themes}}.dump()}});
    ada.send();
    ben.take(ada);
    ada.remove({song('1'), song('2'), k_profile});
    ada.send();
    ben.write(k_profile, "name", "Mine");
    ben.send();
    // A file to each record.
    Library zoe(test::state_library(), 1);
    zoe.sync(files_of(ada));
    zoe.sync(files_of(ben));
    REQUIRE(zoe.row(song('1')));
    REQUIRE(zoe.row(song('2')));

    zoe.remove(k_profile);
    zoe.sync_stopped(Stop::Commit);
    REQUIRE(zoe.stored.size() == 1);
    zoe.write(song('1'), {{"title", "Hope 2"}});
    zoe.write(song('2'), {{"title", "Joy 2"}});
    zoe.stored_first = 1;
    zoe.sync_stopped(Stop::Commit);
    REQUIRE(zoe.stored.size() == 2);
    REQUIRE(zoe.stored.back().last == 3);
    zoe.sync();
    for (const char letter : {'1', '2'}) {
        CHECK(zoe.written(song(letter), "title").size() == 1);
        CHECK(zoe.written(song(letter), "lyrics").empty());
    }
    CHECK(zoe.row(song('1'))->at("title") == "Hope 2");
    CHECK(zoe.row(song('2'))->at("title") == "Joy 2");
    zoe.check({&ada, &ben});
}

TEST_CASE("A record in a folder that the work sent hides goes to its other one, with what was edited since",
          "[db][sync][state]")
{
    const auto why = any_stop();
    // Ben moved 1 and the document into 3, as ada moved 1 into 4 and edited the
    // document. Carl then deleted 3, knowing what ben did: the document, worked
    // on by ada, is all that keeps 3.
    Computer ada("ada");
    Computer ben("ben");
    Computer carl("carl");
    for (const char letter : {'1', '2', '3', '4', '5'}) {
        ada.create(folder(letter), {{"name", "Folder"}});
    }
    ada.create(document('1'), {{"name", "Notes"}, {"folder_id", uid('2')}});
    ada.send();
    ben.take(ada);
    carl.take(ada);
    ben.write(folder('1'), "parent_id", uid('3'));
    ben.write(document('1'), "folder_id", uid('3'));
    ben.send();
    ada.write(folder('1'), "parent_id", uid('4'));
    ada.write(document('1'), "name", "Notes 2");
    ada.send();
    carl.take(ben);
    carl.remove({folder('3')});
    carl.send();
    Library zoe;
    for (const auto* other : {&ada, &ben, &carl}) {
        zoe.sync(files_of(*other));
    }
    REQUIRE(zoe.row(folder('3')));
    REQUIRE(zoe.row(folder('1'))->at("parent_id") == uid('3'));

    zoe.write(document('1'), {{"folder_id", uid('2')}});
    zoe.sync_stopped(why);
    SECTION("nothing since")
    {
        zoe.sync();
        CHECK(zoe.stored.size() == 1);
        CHECK_FALSE(zoe.row(folder('3')));
        CHECK(zoe.row(folder('1'))->at("parent_id") == uid('4'));
    }
    SECTION("renamed since")
    {
        zoe.write(folder('1'), {{"name", "Renamed"}});
        zoe.sync();
        CHECK_FALSE(zoe.stored.back().deleted);
        if (stored_by(why)) {
            CHECK(zoe.row(folder('1'))->at("parent_id") == uid('4'));
        }
        // Sent together, the edit is work in the folder it was in.
        CHECK(zoe.row(folder('3')).has_value() == !stored_by(why));
        CHECK(zoe.row(folder('1'))->at("name") == "Renamed");
    }
    SECTION("another moved into the folder since")
    {
        zoe.write(folder('5'), {{"parent_id", uid('3')}});
        SECTION("as it was") {}
        SECTION("renamed")
        {
            zoe.write(folder('3'), {{"name", "Renamed"}});
        }
        const auto name = zoe.row(folder('3'))->at("name");
        zoe.sync();
        REQUIRE(zoe.row(folder('3')));
        CHECK(zoe.row(folder('3'))->at("name") == name);
        CHECK(zoe.row(folder('5'))->at("parent_id") == uid('3'));
    }
    zoe.check({&ada, &ben, &carl});
}

TEST_CASE("A row kept that its user moved out of a folder they deleted is moved, though the commit failed",
          "[db][sync][state]")
{
    const auto why = GENERATE(Stop::AfterStored, Stop::Commit);
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(document('1'), {{"name", "Here"}, {"folder_id", uid('2')}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    ada.remove({folder('2')});
    ada.send();
    {
        // The document waits here, and with it the folder.
        sync::StateStorage storage(zoe.db);
        auto state = storage.load();
        const auto before = view_of(state);
        const auto folded = changes_of(ada.sent().back().front());
        storage.fold(state, folded);
        storage.keep_stamps(test::arrived(ada.sent().back()).stamps);
        const auto after = view_of(state);
        write_projection(zoe.db, storage, state, {before, after, folded, {}, {{document('1'), {"name"}}}});
        zoe.start();
    }
    REQUIRE(zoe.row(folder('2'))->at("parent_id") == uid('1'));

    zoe.write(folder('2'), {{"parent_id", nullptr}});
    zoe.remove(folder('1'));
    zoe.sync_stopped(why);
    zoe.write(document('1'), {{"name", "Here 2"}});
    zoe.sync();
    CHECK(zoe.row(document('1'))->at("folder_id") == uid('2'));
    CHECK(zoe.row(folder('2'))->at("parent_id").is_null());
    CHECK_FALSE(zoe.row(folder('1')));
    CHECK(zoe.written(folder('2'), "parent_id") == json::array({nullptr}));
    zoe.check({&ada});
}

TEST_CASE("What was sent in part is ended, and the rest of the work is sent again", "[db][sync][state]")
{
    const auto why = GENERATE(Stop::AfterStored, Stop::Commit);
    Computer ada("ada");
    for (const char letter : {'1', '2', '3', '4', '5'}) {
        ada.create(song(letter), {{"title", "0"}});
    }
    ada.send();
    // A file to each record.
    Library zoe(test::state_library(), 1);
    zoe.sync(files_of(ada));
    zoe.remove(song('1'));
    zoe.remove(song('2'));
    zoe.remove(song('3'));
    zoe.write(song('4'), {{"title", "A"}});
    zoe.write(song('5'), {{"title", "A"}});
    zoe.stored_first = GENERATE(range(std::size_t{1}, std::size_t{5}));
    zoe.sync_stopped(why);
    REQUIRE(zoe.stored.size() == *zoe.stored_first);
    REQUIRE(zoe.stored.front().last == 5);

    json last = "A";
    SECTION("nothing since") {}
    SECTION("edited since")
    {
        zoe.write(song('4'), {{"title", "B"}});
        last = "B";
    }
    zoe.sync();
    for (std::size_t i = 0; i < zoe.stored.size(); ++i) {
        CHECK(zoe.stored[i].file.sequence == static_cast<std::int64_t>(i) + 1);
        CHECK((i == 0 || zoe.stored[i].counter > zoe.stored[i - 1].counter));
    }
    for (auto i = *zoe.stored_first; i < 5; ++i) {
        CHECK(zoe.stored[i].last == 5);
        CHECK(zoe.stored[i].records.empty());
        CHECK_FALSE(zoe.stored[i].deleted);
    }
    CHECK_FALSE(zoe.row(song('1')));
    CHECK_FALSE(zoe.row(song('2')));
    CHECK_FALSE(zoe.row(song('3')));
    CHECK(zoe.row(song('4'))->at("title") == last);
    CHECK(zoe.row(song('5'))->at("title") == "A");
    zoe.check({&ada});
}

TEST_CASE("A library's first files hold all of it, though sent in part", "[db][sync][state]")
{
    Library zoe(test::state_library(), 1);
    zoe.write(song('1'), {{"title", "Hope"}, {"lyrics", ""}});
    zoe.write(song('2'), {{"title", "Joy"}, {"lyrics", ""}});
    // As the schema's own rows are, which no mark holds.
    db::SyncBookkeeping(zoe.db).clear_marks();
    SECTION("sent whole") {}
    SECTION("sent in part")
    {
        zoe.stored_first = 1;
        zoe.sync_stopped(GENERATE(Stop::AfterStored, Stop::Commit));
    }
    zoe.sync();
    CHECK(zoe.written(song('1'), "title") == json::array({"Hope"}));
    CHECK(zoe.written(song('2'), "title") == json::array({"Joy"}));
    zoe.check();
}

TEST_CASE("Work done as a sync runs is sent by it", "[db][sync][state]")
{
    Computer ada("ada");
    ada.create(song('1'), {{"title", "0"}});
    ada.create(song('2'), {{"title", "0"}});
    ada.send();
    ada.write(song('1'), "title", "A");
    ada.write(song('2'), "lyrics", "A");
    ada.send();
    Library zoe;
    zoe.state->begin(zoe.who, {});
    zoe.state->take(test::arrived(ada.sent().front()), 0);
    zoe.write(song('1'), {{"title", "Z"}});
    zoe.write(song('2'), {{"title", "Z"}});
    zoe.state->take(test::arrived(ada.sent().back()), 40);

    // Told from the rows as they were before the files came, and counted from
    // the greatest counter read.
    REQUIRE(zoe.stored.size() == 1);
    CHECK(zoe.stored.front().counter == 41);
    CHECK(zoe.stored.front().seen == sync::FileCounts{{"ada", 1}});
    CHECK(zoe.row(song('1'))->at("title") == "Z");
    CHECK(zoe.row(song('2'))->at("title") == "Z");
    CHECK(zoe.row(song('2'))->at("lyrics") == "A");
    zoe.check({&ada});
}

TEST_CASE("A Send deleted stays so though a library put back from a backup still has it", "[db][sync][state]")
{
    const RecordId send{"signage_sends", uid('1')};
    const json fields{{"machine_id", "lobby"}, {"sent_at", "2026-11-30T09:00:00.000Z"},
                      {"sender", "church"},    {"send", "a sealed Send"},
                      {"edition", "{}"}};
    Library before;
    before.write(send, fields);
    before.sync();
    before.remove(send);
    before.sync();
    before.check();

    // As it was before the first of those syncs, with the files of both.
    Library put_back;
    put_back.write(send, fields);
    put_back.stored = before.stored;
    SECTION("synced at once")
    {
        put_back.sync();
        CHECK(put_back.stored.size() == before.stored.size() + 1);
    }
    SECTION("synced after a sync that was stopped")
    {
        put_back.sync_stopped(any_stop());
        put_back.sync();
    }
    CHECK_FALSE(put_back.row(send));
    put_back.check();
}

TEST_CASE("The media files that records own are declared, but for those that cannot be read", "[db][sync][state]")
{
    const auto why = GENERATE(std::optional<Stop>(), Stop::BeforeStored, Stop::AfterStored, Stop::Commit);
    Library zoe;
    zoe.disk = {{"images/a.png", test::media_at("images/a.png")}};
    zoe.write({"image_files", "a.png"}, {{"display_name", "A"}});
    zoe.write({"image_files", "gone.png"}, {{"display_name", "Not there"}});
    if (why) {
        zoe.sync_stopped(*why);
    }
    zoe.sync();
    std::vector<std::string> declared;
    for (const auto& file : zoe.stored) {
        for (const auto& media : file.media) {
            declared.push_back(media.path);
        }
    }
    CHECK(declared == std::vector<std::string>{"images/a.png"});
    const auto kept = db::SyncBookkeeping(zoe.db).media_digests();
    REQUIRE(kept.size() == 1);
    CHECK(kept.front().root == zoe.disk.at("images/a.png").root);
    CHECK(kept.front().version == db::SyncVersion{1, "zoe"});
    zoe.check();

    // Work that owns no other file reads only the one that could not be read.
    zoe.media_read.clear();
    zoe.write({"image_files", "a.png"}, {{"display_name", "Another name"}});
    zoe.write({"image_files", "gone.png"}, {{"display_name", "Another name"}});
    zoe.sync();
    CHECK(zoe.media_read == std::vector<std::string>{"images/gone.png"});
    zoe.check();
}

TEST_CASE("How a media file was declared is kept", "[db][sync][state]")
{
    const auto declares = [](const std::string& machine, const std::string& path) {
        FileChanges file{.file = {machine, 1}, .last = 1, .counter = 1};
        file.media = {{path, 3, std::string(64, 'a'), std::nullopt}};
        return file;
    };
    Library zoe;
    zoe.stored = {declares("zoe", "images/own.png")};
    zoe.sync({declares("ben", "images/ben.png")});
    const auto kept = db::SyncBookkeeping(zoe.db).media_digests();
    REQUIRE(kept.size() == 2);
    CHECK(kept.front().path == "images/ben.png");
    CHECK(kept.front().version == db::SyncVersion{1, "ben"});
    CHECK(kept.back().version == db::SyncVersion{1, "zoe"});
}

TEST_CASE("No write of the app is lost to a sync that runs meanwhile", "[db][sync][state]")
{
    constexpr int k_edits = 300;
    test::ensure_qt_application();
    const test::TempDir dir;
    const auto path = dir.path / "library.sqlite";
    auto made = db::Database::open_file(path);
    REQUIRE(db::ensure_schema(made));
    db::create_state_tables(made);
    Library zoe(std::move(made));
    zoe.write(song('1'), {{"title", "0"}, {"lyrics", ""}});
    zoe.sync();

    // The last title the app has committed.
    std::atomic<int> title = 0;
    std::atomic<bool> done = false;
    std::string failed;
    std::jthread app([&] {
        try {
            auto db = db::Database::open_file(path);
            for (int i = 1; i <= k_edits; ++i) {
                test::write_record(db, "songs", uid('1'), {{"title", std::to_string(i)}});
                title = i;
            }
        } catch (const std::exception& e) {
            failed = e.what();
        }
        done = true;
    });
    int lost = 0;
    while (!done) {
        zoe.sync();
        const int written = title;
        lost += std::stoi(zoe.row(song('1'))->at("title").get<std::string>()) < written ? 1 : 0;
    }
    app.join();
    CHECK(failed.empty());
    CHECK(lost == 0);
    zoe.sync();
    CHECK(zoe.written(song('1'), "title").back() == std::to_string(k_edits));
    zoe.check();
}

TEST_CASE("The app waits for no file to be read or written, but one that writes on and on", "[db][sync][state]")
{
    test::ensure_qt_application();
    const test::TempDir dir;
    const auto path = dir.path / "library.sqlite";
    auto made = db::Database::open_file(path);
    REQUIRE(db::ensure_schema(made));
    db::create_state_tables(made);
    Library zoe(std::move(made));
    auto app = db::Database::open_file(path);
    app.exec("PRAGMA busy_timeout = 0");
    const auto app_may_write = [&app] {
        try {
            const db::Transaction write(app);
            return true;
        } catch (const db::DatabaseError&) {
            return false;
        }
    };
    int written = 0;
    int written_as_it_waited = 0;
    zoe.write(song('1'), {{"title", "Hope"}, {"lyrics", ""}});
    zoe.write({"image_files", "0.png"}, {{"display_name", "0"}});
    zoe.when_media_is_read = [&] {
        CHECK(app_may_write());
        // Nor is a read of the library left open meanwhile.
        CHECK(zoe.db.begin_read());
        zoe.db.end_read();
    };

    SECTION("it writes nothing meanwhile")
    {
        zoe.when_a_file_is_written = [&] {
            ++written;
            CHECK(app_may_write());
        };
        zoe.sync();
        CHECK(written == 1);
        CHECK(zoe.media_read.size() == 1);
    }
    SECTION("it adds a song each time")
    {
        zoe.when_a_file_is_written = [&] {
            ++written;
            if (app_may_write()) {
                test::write_record(app, "songs", uid('2'), {{"title", std::to_string(written)}, {"lyrics", ""}});
            } else {
                ++written_as_it_waited;
            }
        };
        zoe.sync();
        CHECK(written == 4);
        CHECK(written_as_it_waited == 1);
        CHECK(zoe.media_read.size() == 1);
        // All it had written by then.
        CHECK(zoe.written(song('2'), "title") == json::array({"3"}));
    }
    SECTION("it adds a song each time, until it is told")
    {
        std::vector<int> told;
        zoe.before_the_last_try = [&](auto) { told.push_back(written); };
        zoe.when_a_file_is_written = [&] {
            ++written;
            if (told.empty() && app_may_write()) {
                test::write_record(app, "songs", uid('2'), {{"title", std::to_string(written)}, {"lyrics", ""}});
            }
            written_as_it_waited += app_may_write() ? 0 : 1;
        };
        zoe.sync();
        CHECK(told == std::vector{2});
        CHECK(written == 3);
        CHECK(written_as_it_waited == 0);
        CHECK(zoe.written(song('2'), "title") == json::array({"2"}));
    }
    SECTION("it changes what the sync sends each time")
    {
        zoe.when_a_file_is_written = [&] {
            ++written;
            if (app_may_write()) {
                test::write_record(app, "songs", uid('1'), {{"title", std::to_string(written)}});
            }
        };
        zoe.state->begin(zoe.who, zoe.own());
        // The rows it compares the state with are the last it read: no other is written.
        CHECK(zoe.state->take({}, 0).written.empty());
        CHECK(written == 4);
        CHECK(zoe.row(song('1'))->at("title") == "3");
        CHECK(zoe.written(song('1'), "title") == json::array({"3"}));
    }
    SECTION("it adds a picture each time")
    {
        int added = 0;
        zoe.disk = {{"images/1.png", test::media_at("images/1.png")}};
        zoe.when_a_file_is_written = [&] {
            if (added < 6 && app_may_write()) {
                ++added;
                test::write_record(app, "image_files", std::to_string(added) + ".png", {{"display_name", ""}});
            }
        };
        zoe.sync();
        CHECK(added == 6);
        REQUIRE(zoe.stored.size() == 1);
        CHECK(zoe.stored.front().records.size() == 8);
        // Each once, though only that of the second look is there to be read.
        CHECK(zoe.media_read.size() == 7);
        CHECK(zoe.stored.front().media == std::vector{zoe.disk.at("images/1.png")});
    }
    SECTION("it adds a picture as each is read, which counts for nothing in how long a try took")
    {
        using Clock = std::chrono::steady_clock;
        int added = 0;
        Clock::duration reading{};
        zoe.when_media_is_read = [&] {
            const auto from = Clock::now();
            while (Clock::now() - from < std::chrono::milliseconds(200)) {
                continue;
            }
            if (added < 2) {
                test::write_record(app, "image_files", std::to_string(++added) + ".png", {{"display_name", ""}});
            }
            reading += Clock::now() - from;
        };
        int told = 0;
        const auto began = Clock::now();
        zoe.before_the_last_try = [&](Clock::duration took) {
            ++told;
            CHECK(took + reading <= Clock::now() - began);
        };
        zoe.sync();
        CHECK(told == 1);
        CHECK(zoe.media_read.size() == 3);
        zoe.when_media_is_read = [] {};
    }
    zoe.when_a_file_is_written = [] {};
    zoe.check();
}

TEST_CASE("Work not sent goes once the computer only views", "[db][sync][state]")
{
    const auto why = any_stop();
    Computer ada("ada");
    ada.create(song('1'), {{"title", "0"}});
    ada.create(song('2'), {{"title", "0"}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    zoe.write(song('1'), {{"title", "A"}});
    zoe.sync_stopped(why);
    zoe.write(song('1'), {{"title", "B"}});
    zoe.write(song('3'), {{"title", "New"}, {"lyrics", ""}});
    zoe.remove(song('2'));

    // It goes too when it may edit again by the next sync.
    zoe.who.edits = GENERATE(false, true);
    zoe.state->discard_unsent();
    zoe.sync();
    CHECK(zoe.stored.size() == (stored_by(why) ? 1 : 0));
    CHECK(zoe.row(song('1'))->at("title") == (stored_by(why) ? "A" : "0"));
    CHECK(zoe.row(song('2')));
    CHECK_FALSE(zoe.row(song('3')));
    zoe.check({&ada});

    // What is done there later is undone too.
    zoe.write(song('1'), {{"title", "C"}});
    zoe.sync();
    CHECK(zoe.stored.size() == (stored_by(why) ? 1U : 0U) + (zoe.who.edits ? 1U : 0U));
    CHECK((zoe.row(song('1'))->at("title") == "C") == zoe.who.edits);
    zoe.check({&ada});
}

TEST_CASE("A viewer that joins knows whose library it has before the file that says so comes", "[db][sync][state]")
{
    Library founder;
    founder.library_uid = uid('f');
    test::set_library_uid(founder.db, uid('f'));
    founder.write(song('1'), {{"title", "Hope"}, {"lyrics", ""}});
    founder.sync();
    Computer ada("ada");
    ada.create(song('2'), {{"title", "Joy"}});
    ada.send();

    Library vi;
    vi.who = {.machines = {"vi"}, .name = "Vi's laptop", .edits = false};
    test::set_library_uid(vi.db, uid('f'));
    vi.sync(files_of(ada));
    CHECK(db::library_uid(vi.db) == uid('f'));
    CHECK(vi.row(song('2')));
    vi.sync(founder.stored);
    CHECK(db::library_uid(vi.db) == uid('f'));
    CHECK(vi.row(song('1')));
    CHECK(vi.stored.empty());
}

TEST_CASE("Work counts past all that was read, as far as others take it", "[db][sync][state]")
{
    const auto far_ahead = sync::k_max_counter - 1;
    const auto sends = [](Library& library, std::int64_t counter_read) {
        library.write(song('1'), {{"title", std::to_string(library.stored.size())}, {"lyrics", ""}});
        library.state->take({}, counter_read);
        return library.stored.back().counter;
    };
    Library zoe;
    SECTION("of what was sent")
    {
        zoe.state->begin(zoe.who, {});
        CHECK(sends(zoe, 5) == 6);
        CHECK(sends(zoe, 5) == 7);
        CHECK(sends(zoe, 2047) == 2048);
        // One whose writer's earlier file is missing may count anything.
        CHECK(sends(zoe, far_ahead) == sync::most_counter(4));
        CHECK(sends(zoe, far_ahead) == sync::most_counter(5));
    }
    SECTION("of a copy")
    {
        Computer ada("ada");
        ada.create(song('1'), {{"title", "Hope"}});
        ada.send();
        ada.write(song('1'), "title", "Ada's");
        ada.send();
        ada.write(song('1'), "title", "Ada's own");
        ada.send();
        zoe.sync({files_of(ada).front()});
        CHECK(sends(zoe, 0) == 2);
        auto rest = files_of(ada);
        rest.erase(rest.begin());
        zoe.state->take(test::arrived(rest), far_ahead);
        CHECK(zoe.stored.size() == 2);
        CHECK(zoe.stored.back().counter == sync::most_counter(5));
    }
    SECTION("of what follows her own, whatever that counts")
    {
        // Sent before a commit that failed, when she held more.
        FileChanges own;
        own.file = {"zoe", 1};
        own.last = 1;
        own.counter = 5000;
        zoe.stored.push_back(own);
        zoe.state->begin(zoe.who, zoe.own());
        CHECK(sends(zoe, 0) == 5001);
        CHECK(sends(zoe, far_ahead) == 5002);
    }
}

TEST_CASE("A song or a document changed on two computers keeps both", "[db][sync][copies]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "One"}});
    ada.create(folder('2'), {{"name", "Two"}});
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "One"}, {"capo", 2}});
    ada.add_words(song('1'), "topics", {"grace", "love"});
    ada.order_words(song('1'), "topics", {"love", "grace"});
    ada.create(document('1'), {{"name", "Notes"}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    // Ada's next file counts past zoe's.
    ada.create(song('9'), {{"title", "Other"}});
    ada.send();

    SECTION("a copy holds what she had, with her last edits")
    {
        ada.write(song('1'), "lyrics", "Ada's");
        ada.write(song('1'), "transpose", 5);
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Zoe's"}, {"transpose", -3}});
        zoe.state->begin(zoe.who, {});
        zoe.state->take(test::arrived({ada.sent()[1].front(), ada.sent()[2].front()}), 0);
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ada's");
        CHECK(zoe.row(song('1'))->at("transpose") == 5);
        const auto copies = others_in(zoe.db, song('1'));
        REQUIRE(copies.size() == 2);
        const auto uid_of_copy = *copies.begin() == uid('9') ? *copies.rbegin() : *copies.begin();
        const auto copy = zoe.row({"songs", uid_of_copy});
        CHECK(copy->at("title") == "Hope (from Zoe's laptop)");
        CHECK(copy->at("lyrics") == "Zoe's");
        CHECK(copy->at("capo") == 2);
        CHECK(copy->at("transpose") == -3);
        CHECK(json::parse(copy->at("topics").get<std::string>()) == json::array({"love", "grace"}));
        CHECK(zoe.stored.back().seen == sync::FileCounts{{"ada", 3}});
        CHECK(zoe.stored.back().counter == zoe.state->state().greatest_counter);
    }
    SECTION("what a document holds likewise")
    {
        const std::string adas = R"({"by":"ada","schema_version":1})";
        const std::string zoes = R"({"by":"zoe","schema_version":1})";
        ada.write(document('1'), "document", adas);
        ada.send();
        zoe.write(document('1'), {{"document", zoes}});
        zoe.sync(files_of(ada));
        CHECK(zoe.row(document('1'))->at("document") == adas);
        const auto copies = others_in(zoe.db, document('1'));
        REQUIRE(copies.size() == 1);
        const auto copy = zoe.row({"freeform_items", *copies.begin()});
        CHECK(copy->at("name") == "Notes (from Zoe's laptop)");
        CHECK(copy->at("document") == zoes);
    }
    SECTION("moved into two folders, the copy is in hers")
    {
        ada.write(document('1'), "folder_id", uid('1'));
        ada.send();
        zoe.write(document('1'), {{"folder_id", uid('2')}});
        zoe.sync(files_of(ada));
        CHECK(zoe.row(document('1'))->at("folder_id") == uid('1'));
        const auto copies = others_in(zoe.db, document('1'));
        REQUIRE(copies.size() == 1);
        CHECK(zoe.row({"freeform_items", *copies.begin()})->at("folder_id") == uid('2'));
        // The copy is no work on her folder.
        CHECK(zoe.stored.back().records.size() == 1);
    }
    SECTION("a copy in a folder deleted meanwhile is not shown, and does not bring it back")
    {
        ada.write(document('1'), "folder_id", uid('1'));
        ada.send();
        ada.remove({folder('2')});
        ada.send();
        zoe.write(document('1'), {{"folder_id", uid('2')}});
        zoe.sync();
        auto files = files_of(ada);
        files.back().seen["zoe"] = 1;
        files.back().deleted->seen["zoe"] = 1;
        zoe.sync(files);
        REQUIRE(zoe.stored.size() == 2);
        CHECK_FALSE(zoe.row(folder('2')));
        CHECK(others_in(zoe.db, document('1')).empty());
        return;
    }
    SECTION("the same change makes none")
    {
        ada.write(song('1'), "lyrics", "Both");
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Both"}});
        zoe.sync(files_of(ada));
        CHECK(others_in(zoe.db, song('1')).size() == 1);
    }
    SECTION("nor do a key to play in and words")
    {
        ada.write(song('1'), "capo", 5);
        ada.write(song('1'), "transpose", 5);
        ada.write(song('1'), "play_spelling", "flats");
        ada.add_words(song('1'), "topics", {"joy"});
        ada.order_words(song('1'), "topics", {"love", "grace", "joy"});
        ada.send();
        zoe.write(song('1'), {{"capo", 3},
                              {"transpose", -3},
                              {"play_spelling", "sharps"},
                              {"topics", R"(["love"])"}});
        zoe.sync(files_of(ada));
        CHECK(zoe.row(song('1'))->at("capo") == 5);
        CHECK(zoe.row(song('1'))->at("transpose") == 5);
        CHECK(zoe.row(song('1'))->at("play_spelling") == "flats");
        CHECK(others_in(zoe.db, song('1')).size() == 1);
    }
    SECTION("nor does one deleted since")
    {
        ada.write(song('1'), "copyright", "Ada's");
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        if (GENERATE(false, true)) {
            zoe.who.machines = {"zoe", "zoe2"};
        }
        zoe.remove(song('1'));
        zoe.sync(files_of(ada));
        // Ada's edit brought it back.
        REQUIRE(zoe.row(song('1'))->at("lyrics") == "Zoe's");
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        zoe.sync(files_of(ada));
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ada's");
        CHECK(others_in(zoe.db, song('1')).size() == 1);
    }
    SECTION("deleted under an id she had before the one she wrote under, it was not deleted since")
    {
        ada.write(song('1'), "copyright", "Ada's");
        ada.send();
        // The delete's file has a greater number than the write's.
        for (const auto* meter : {"8.6.8.6", "8.8.8.8"}) {
            zoe.write(song('1'), {{"meter", meter}});
            zoe.sync();
        }
        zoe.remove(song('1'));
        zoe.sync(files_of(ada));
        REQUIRE(zoe.row(song('1')));
        zoe.who.machines = {"zoe", "zoe2"};
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        for (const char letter : {'7', '8'}) {
            ada.create(song(letter), {{"title", "Other"}});
            ada.send();
        }
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        zoe.sync(files_of(ada));
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ada's");
        CHECK(others_in(zoe.db, song('1')).size() == 4);
    }
    SECTION("nor does one not shown as the change came")
    {
        Computer ben("ben");
        ben.take(ada, 1);
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        ada.remove({song('1')});
        ada.send();
        // Ben's edit brings back what ada deleted, which zoe's kept till now.
        FileChanges deleted = ada.sent().back().front();
        deleted.deleted->seen["zoe"] = 1;
        deleted.seen["zoe"] = 1;
        ben.create(song('8'), {{"title", "Other"}});
        ben.send();
        ben.write(song('1'), "lyrics", "Ben's");
        ben.send();
        zoe.sync({ada.sent()[1].front(), deleted});
        REQUIRE_FALSE(zoe.row(song('1')));
        zoe.sync(files_of(ben));
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ben's");
        CHECK(others_in(zoe.db, song('1')) == std::set{uid('8'), uid('9')});
        return;
    }
    SECTION("nor does a change that another in the same sync beat, made knowing of hers")
    {
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        FileChanges later;
        later.file = {"ben", 1};
        later.last = 1;
        later.counter = 90;
        later.seen = {{"ada", 1}, {"zoe", 1}};
        later.records[song('1')].fields["lyrics"] = {"Ben's"};
        zoe.sync({ada.sent()[1].front(), ada.sent()[2].front(), later});
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ben's");
        CHECK(others_in(zoe.db, song('1')) == std::set{uid('9')});
        return;
    }
    SECTION("nor does a change made knowing of hers")
    {
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        FileChanges later;
        later.file = {"ben", 1};
        later.last = 1;
        later.counter = 90;
        later.seen = {{"ada", 1}, {"zoe", 1}};
        later.records[song('1')].fields["lyrics"] = {"Ben's"};
        zoe.sync({later});
        CHECK(zoe.row(song('1'))->at("lyrics") == "Ben's");
        CHECK(others_in(zoe.db, song('1')).empty());
        return;
    }
    SECTION("nor does one who only views")
    {
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        zoe.who.edits = false;
        zoe.sync(files_of(ada));
        CHECK(others_in(zoe.db, song('1')).size() == 1);
    }
    SECTION("one who sends under another id since makes one")
    {
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        zoe.who.machines = {"zoe", "zoe2"};
        zoe.sync(files_of(ada));
        CHECK(others_in(zoe.db, song('1')).size() == 2);
        CHECK(zoe.stored.back().file == sync::FileId{"zoe2", 1});
    }
    SECTION("and so does work of hers that beats it, sent under the id she had before")
    {
        zoe.who.machines = {"zoe", "zoe2"};
        zoe.write(song('1'), {{"lyrics", "Zoe's"}});
        zoe.sync();
        FileChanges earlier;
        earlier.file = {"zoe", 1};
        earlier.last = 1;
        earlier.counter = 90;
        earlier.seen = {{"ada", 1}};
        earlier.records[song('1')].fields["lyrics"] = {"Zoe's, before"};
        zoe.sync({earlier});
        CHECK(zoe.row(song('1'))->at("lyrics") == "Zoe's, before");
        const auto copies = others_in(zoe.db, song('1'));
        REQUIRE(copies.size() == 1);
        CHECK(zoe.row({"songs", *copies.begin()})->at("lyrics") == "Zoe's");
        return;
    }
    zoe.check({&ada});
}

TEST_CASE("What loses to others' files at once is in one copy, and at two syncs in two", "[db][sync][copies]")
{
    Computer ada("ada");
    Computer bea("bea");
    ada.create(song('1'), {{"title", "Grace"}, {"lyrics", "V0"}});
    ada.send();
    bea.take(ada);
    // Files that count past zoe's.
    for (const char letter : {'7', '8', '9'}) {
        ada.create(song(letter), {{"title", "Other"}});
        ada.send();
    }
    for (const char letter : {'5', '6'}) {
        bea.create(song(letter), {{"title", "Other"}});
        bea.send();
    }
    Library zoe;
    zoe.sync({ada.sent().front().front()});
    zoe.write(song('1'), {{"title", "Grace (Easter)"}});
    zoe.sync();
    zoe.write(song('1'), {{"lyrics", "V1"}});
    zoe.sync();
    ada.write(song('1'), "title", "Grace (Choir)");
    ada.write(song('1'), "lyrics", "V2");
    ada.send();
    bea.write(song('1'), "title", "Grace (Bea)");
    bea.send();
    REQUIRE(zoe.stored.back().counter == 3);
    REQUIRE(bea.sent().back().front().counter == 4);
    REQUIRE(ada.sent().back().front().counter == 5);
    const auto copy_of = [](int counter) {
        return RecordId{"songs", crypto::sha256_hex("copy songs " + uid('1') + " " + std::to_string(counter) + " zoe")
                                     .substr(0, 32)};
    };

    SECTION("in one batch")
    {
        const auto why = GENERATE(Stop::AfterStored, Stop::Commit);
        auto files = files_of(ada);
        files.erase(files.begin());
        zoe.sync_stopped(why, files);
        zoe.sync(files);
        const auto copy = zoe.row(copy_of(3));
        REQUIRE(copy);
        CHECK(copy->at("title") == "Grace (Easter) (from Zoe's laptop)");
        CHECK(copy->at("lyrics") == "V1");
        CHECK_FALSE(zoe.row(copy_of(2)));
        CHECK(zoe.stored.size() == 3);
        zoe.check({&ada});
    }
    SECTION("in one batch, each to another file")
    {
        zoe.write(song('1'), {{"title", "Grace (Advent)"}});
        zoe.sync();
        bea.write(song('1'), "title", "Grace (Bea's)");
        bea.send();
        REQUIRE(zoe.stored.back().counter == 4);
        REQUIRE(bea.sent().back().front().counter == 5);
        auto files = files_of(ada);
        files.erase(files.begin());
        const bool adas_first = GENERATE(true, false);
        const auto beas = files_of(bea);
        files.insert(adas_first ? files.end() : files.begin(), beas.begin(), beas.end());
        zoe.sync(files);
        CHECK(zoe.row(song('1'))->at("title") == "Grace (Bea's)");
        CHECK(zoe.row(song('1'))->at("lyrics") == "V2");
        const auto copy = zoe.row(copy_of(4));
        REQUIRE(copy);
        CHECK(copy->at("title") == "Grace (Advent) (from Zoe's laptop)");
        CHECK(copy->at("lyrics") == "V1");
        CHECK_FALSE(zoe.row(copy_of(3)));
        CHECK_FALSE(zoe.row(copy_of(2)));
        zoe.check({&ada, &bea});
        return;
    }
    SECTION("in two")
    {
        zoe.sync(files_of(bea));
        const auto first = zoe.row(copy_of(2));
        REQUIRE(first);
        CHECK(first->at("title") == "Grace (Easter) (from Zoe's laptop)");
        CHECK(first->at("lyrics") == "V1");
        zoe.sync(files_of(ada));
        const auto second = zoe.row(copy_of(3));
        REQUIRE(second);
        CHECK(second->at("title") == "Grace (Bea) (from Zoe's laptop)");
        CHECK(second->at("lyrics") == "V1");
        zoe.check({&ada, &bea});
    }
    CHECK(zoe.row(song('1'))->at("title") == "Grace (Choir)");
    CHECK(zoe.row(song('1'))->at("lyrics") == "V2");
}

TEST_CASE("Work that a snapshot's writes beat is copied as if their files beat it", "[sync][copies]")
{
    auto db = test::memory_library();
    db::RecordRows rows(db);
    const std::map<std::string, json> defaults{{"songs", rows.defaults("songs")},
                                               {"freeform_items", rows.defaults("freeform_items")}};
    // What ``mine`` makes as ``folded`` comes in: files' changes, or a
    // snapshot's state.
    const auto copies = [&](const Computer& mine, const sync::ReplicatedState& folded) {
        auto after = mine.state();
        join(after, folded);
        const auto view = view_of(after);
        return copies_of({mine.state(), mine.view()}, {after, view}, folded,
                         {.machines = {mine.machine()}, .name = "Ada's laptop"}, defaults);
    };
    Computer ada("ada");
    Computer zoe("zoe");
    ada.create(folder('a'), {{"name", "A"}});
    ada.create(folder('b'), {{"name", "B"}});
    ada.create(folder('c'), {{"name", "C"}});
    ada.create(document('1'), {{"folder_id", uid('a')}, {"name", "Notes"}});
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "One"}});
    ada.send();
    zoe.take(ada);

    SECTION("a song")
    {
        ada.write(song('1'), "lyrics", "Ada's");
        ada.send();
        SECTION("changed by both")
        {
            zoe.write(song('1'), "lyrics", "Zoe's");
            zoe.send();
            const auto by_file = copies(ada, changes_of(zoe.sent().back().front()));
            REQUIRE(by_file.size() == 1);
            CHECK(by_file.begin()->second.fields.at("lyrics").value == "Ada's");
            CHECK(copies(ada, zoe.state()) == by_file);
            // What is read is here, and is not hers.
            ada.take(zoe);
            zoe.write(song('1'), "copyright", "Zoe's");
            zoe.send();
            CHECK(copies(ada, zoe.state()).empty());
        }
        SECTION("changed by one who knew")
        {
            zoe.take(ada);
            zoe.write(song('1'), "lyrics", "Zoe's");
            zoe.send();
            CHECK(copies(ada, changes_of(zoe.sent().back().front())).empty());
            CHECK(copies(ada, zoe.state()).empty());
        }
    }
    SECTION("a document moved by both")
    {
        ada.write(document('1'), "folder_id", uid('b'));
        ada.send();
        zoe.write(document('1'), "folder_id", uid('c'));
        zoe.send();
        const auto by_file = copies(ada, changes_of(zoe.sent().back().front()));
        REQUIRE(by_file.size() == 1);
        CHECK(by_file.begin()->second.fields.at("folder_id").value == uid('b'));
        CHECK(copies(ada, zoe.state()) == by_file);
    }
    SECTION("a document whose folder comes back reads a move that was here")
    {
        ada.write(document('1'), "folder_id", uid('b'));
        ada.send();
        zoe.write(document('1'), "folder_id", uid('c'));
        zoe.send();
        Computer ben("ben");
        ben.take(ada, 1);
        ben.take(zoe);
        ben.remove({folder('c')});
        ben.send();
        auto both = changes_of(zoe.sent().back().front());
        join(both, changes_of(ben.sent().back().front()));
        CHECK(copies(ada, both).empty());
        ada.take(zoe);
        ada.take(ben);
        REQUIRE(ada.view().records.at(document('1')).owners.at("folder_id") == uid('b'));

        zoe.write(folder('c'), "name", "C, renamed");
        zoe.send();
        CHECK(copies(ada, changes_of(zoe.sent().back().front())).empty());
        CHECK(copies(ada, zoe.state()).empty());
        ada.take(zoe);
        CHECK(ada.view().records.at(document('1')).owners.at("folder_id") == uid('c'));
    }
}

TEST_CASE("A copy whose commit failed is made once", "[db][sync][copies]")
{
    const auto why = any_stop();
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "One"}});
    ada.send();
    Library zoe;
    zoe.sync(files_of(ada));
    ada.create(song('9'), {{"title", "Other"}});
    ada.send();
    ada.write(song('1'), "lyrics", "Ada's");
    ada.send();
    zoe.write(song('1'), {{"lyrics", "Zoe's"}});
    zoe.sync();
    const std::vector<FileChanges> batch{ada.sent()[1].front(), ada.sent()[2].front()};
    zoe.sync_stopped(why, batch);
    CHECK(zoe.stored.size() == (stored_by(why) ? 2 : 1));
    const auto newest = zoe.db.query_int64("SELECT seq FROM sqlite_sequence WHERE name = 'songs'");

    zoe.sync(batch);
    CHECK(zoe.stored.size() == 2);
    auto copies = others_in(zoe.db, song('1'));
    copies.erase(uid('9'));
    REQUIRE(copies.size() == 1);
    CHECK(zoe.row({"songs", *copies.begin()})->at("lyrics") == "Zoe's");
    CHECK(db::record_id(zoe.db, "songs", *copies.begin()) > newest);
    zoe.check({&ada});
}
