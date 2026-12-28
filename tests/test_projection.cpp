// The rows a library shows of its replicated state (sync/projection.hpp), and
// how they are written (sync/projection_writer.hpp).

#include "record_writes.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_outbox.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/rows.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::RecordId;
using test::Computer;
using test::uid;

namespace {

/// One whose rows are all of files it was given.
struct Library : test::StateLibrary {
    Library() { joins(); }
};

RecordId folder(char letter)
{
    return {"freeform_folders", uid(letter)};
}

}  // namespace

TEST_CASE("The rows are the state's however its files come", "[db][sync][projection]")
{
    for (unsigned seed = 0; seed < 20; ++seed) {
        CAPTURE(seed);
        const auto sent = test::random_history(seed, 60, [](const Computer&) {});
        Library library;
        test::Dice dice(seed);
        std::vector<FileChanges> batch;
        test::in_mixed_order(sent, dice, [&](const std::vector<FileChanges>& files) {
            batch.insert(batch.end(), files.begin(), files.end());
            if (dice.one_in(2)) {
                library.take(std::exchange(batch, {}));
                library.check_shown();
                CHECK(db::marked_records(library.db).empty());
            }
        });
        library.take(batch);
        library.check_shown();
        CHECK(library.take({}).empty());
    }
}

TEST_CASE("A row that moved out of a folder stays when the folder goes, ON DELETE CASCADE or not",
          "[db][sync][projection]")
{
    // Two whose rows a deleted owner takes with it, and one whose it lets go of.
    const auto [table, owners, field] =
        GENERATE(std::tuple("image_folders", "image_folders", "parent_id"),
                 std::tuple("signage_routes", "signage_outputs", "output_id"),
                 std::tuple("freeform_items", "freeform_folders", "folder_id"));
    const RecordId old_owner{owners, uid('1')};
    const RecordId new_owner{owners, uid('2')};
    const RecordId program{"signage_programs", uid('p')};
    const bool in_program = old_owner.table == "signage_outputs";
    const RecordId moved{table, in_program ? program.key + "/machine/left" : uid('3')};
    Computer ada("ada");
    if (in_program) {
        ada.create(program, {{"name", "Lobby"}});
    }
    for (const auto& owner : {old_owner, new_owner}) {
        ada.create(owner, in_program ? std::map<std::string, json>{{"program_id", program.key}}
                                     : std::map<std::string, json>{{"name", "Folder"}});
    }
    ada.create(moved, {{field, old_owner.key}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    const auto rowid = [&] {
        return library.db.query_int64("SELECT rowid FROM " + moved.table
                                      + (in_program ? "" : " WHERE uid = '" + moved.key + "'"));
    };
    const auto before = rowid();
    REQUIRE(before > 0);

    // The new owner's row is there already, or comes in the same batch as the
    // delete of the old one.
    ada.write(moved, field, new_owner.key);
    ada.send();
    const auto move = ada.sent().back();
    ada.remove({old_owner});
    ada.send();
    library.take({move.front(), ada.sent().back().front()});

    library.check_shown();
    CHECK(rowid() == before);
    CHECK_FALSE(library.row(old_owner));
}

TEST_CASE("A record shown again has a new id, and what names it names that one", "[db][sync][projection]")
{
    const RecordId song{"songs", uid('1')};
    const RecordId profile{"style_profiles", uid('1')};
    const RecordId active{"app_settings", "active_profile_id"};
    Computer ada("ada");
    Computer ben("ben");
    ada.create(song, {{"title", "Hope"}});
    ada.create(profile, {{"name", "Default"}, {"data", json{{"songs", {{song.key, {{"main", "t1"}}}}}}.dump()}});
    ada.create(active, {{"value", json(profile.key).dump()}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    const auto first = library.id_of(song);
    ben.take(ada);
    ada.remove({song});
    ada.send();
    library.take(ada.sent().back());
    CHECK(json::parse(library.row(profile)->at("data").get<std::string>()).at("songs").empty());
    const auto other = library.db.query_int64("SELECT id FROM style_profiles");
    CHECK(library.db.query_int64("SELECT value FROM app_settings") == other);

    // An edit made without knowing of the delete; its file says nothing of the
    // profile.
    ben.write(song, "title", "Hope 2");
    ben.send();
    const auto written = library.take(ben.sent().back());

    CHECK(written == std::set<RecordId>{song, profile});
    CHECK(library.id_of(song) > first);
    CHECK(json::parse(library.row(profile)->at("data").get<std::string>()).at("songs").contains(song.key));
    library.check_shown();
}

TEST_CASE("Rows read before one was added are read again: it may have the number that one of them names",
          "[db][sync][projection]")
{
    const RecordId song{"songs", uid('1')};
    const RecordId next{"songs", uid('2')};
    const RecordId profile{"style_profiles", uid('1')};
    const auto naming = [](const std::string& key) {
        return json{{"songs", {{key, {{"main", "t1"}}}}}}.dump();
    };
    Computer ada("ada");
    ada.create(song, {{"title", "Hope"}});
    ada.create(profile, {{"name", "Default"}, {"data", naming(song.key)}});
    ada.send();
    Library library;
    library.take(ada.sent().back());

    // It names a song that is not there, by the number that the next one gets.
    library.db.exec("UPDATE style_profiles SET data = '" + naming(std::to_string(*library.id_of(song) + 1)) + "'");
    const auto songs = [&] { return json::parse(library.row(profile)->at("data").get<std::string>()).at("songs"); };
    REQUIRE(songs().empty());
    const auto read = sync::read_rows(library.db, library.view, {profile}).records;
    ada.write(profile, "data", R"({"songs":{}})");
    ada.create(next, {{"title", "Joy"}});
    ada.send();
    library.rows_read = &read;
    library.take(ada.sent().back());
    CHECK(library.id_of(next) == *library.id_of(song) + 1);
    CHECK(songs().empty());
}

TEST_CASE("Rows added together that name each other hold each other's ids", "[db][sync][projection]")
{
    const RecordId service{"services", uid('1')};
    const RecordId first{"service_items", uid('1')};
    const RecordId second{"service_items", uid('2')};
    const auto plays = [](const RecordId& other) {
        return json{{"actions", json::array({json{{"play", other.key}}})}}.dump();
    };
    Computer ada("ada");
    ada.create(service, {{"name", "Sabbath"}});
    ada.create(first, {{"service_id", service.key}, {"data", plays(second)}});
    ada.create(second, {{"service_id", service.key}, {"data", plays(first)}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.check_shown();
    CHECK(json::parse(library.row(first)->at("data").get<std::string>()) == json::parse(plays(second)));
}

TEST_CASE("Folders are added from the top down", "[db][sync][projection]")
{
    Computer ada("ada");
    ada.create(folder('3'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Middle"}, {"parent_id", uid('3')}});
    ada.create(folder('1'), {{"name", "Bottom"}, {"parent_id", uid('2')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.check_shown();
    CHECK(library.id_of(folder('3')) < library.id_of(folder('2')));
    CHECK(library.id_of(folder('2')) < library.id_of(folder('1')));
}

TEST_CASE("Folders in folders met before are added after them all the same", "[db][sync][projection]")
{
    // In the order of their uids, 1 is met first, and 5 on the way up from it.
    Computer ada("ada");
    ada.create(folder('5'), {{"name", "Top"}});
    ada.create(folder('1'), {{"name", "Beside"}, {"parent_id", uid('5')}});
    ada.create(folder('3'), {{"name", "Middle"}, {"parent_id", uid('5')}});
    ada.create(folder('2'), {{"name", "Bottom"}, {"parent_id", uid('3')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.check_shown();
    for (const auto& [above, below] : {std::pair('5', '1'), std::pair('5', '3'), std::pair('3', '2')}) {
        CHECK(library.id_of(folder(above)) < library.id_of(folder(below)));
    }
}

TEST_CASE("Only what reads otherwise is written", "[db][sync][projection]")
{
    const RecordId service{"services", uid('1')};
    const RecordId row{"service_items", uid('1')};
    Computer ada("ada");
    ada.create(service, {{"name", "Sabbath"}});
    ada.create(row, {{"service_id", service.key}, {"data", R"({"a":1,"b":2})"}});
    ada.send();
    Library library;
    library.take(ada.sent().back());

    // As the app may write it: another order, a space, an empty list.
    library.db.exec(R"(UPDATE service_items SET data = '{"b": 2, "a": 1, "actions": []}')");
    ada.write(row, "data", R"({"a":1,"b":2})");
    ada.write(service, "name", "Vespers");
    ada.send();
    CHECK(library.take(ada.sent().back()) == std::set<RecordId>{service});
    CHECK(library.db.query_int64("SELECT count(*) FROM service_items WHERE data LIKE '%actions%'") == 1);

    CHECK(sync::same_value(service, "tags", R"(["a", "b"])", R"(["a","b"])"));
    CHECK_FALSE(sync::same_value(service, "tags", R"(["a","b"])", R"(["b","a"])"));
    CHECK_FALSE(sync::same_value(row, "data", "{", "{ "));
    CHECK_FALSE(sync::same_value(service, "name", R"({"a":1})", R"({"a": 1})"));
}

TEST_CASE("A field no file wrote holds the schema's default", "[db][sync][projection]")
{
    Computer ada("ada");
    const RecordId song{"songs", uid('1')};
    ada.create(song, {{"title", "Hope"}});
    ada.send();
    const auto state = ada.state();
    auto db = test::memory_library();
    db::RecordRows rows(db);
    const auto doc = projected(state, view_of(state), song, rows.defaults("songs"));
    CHECK(doc.at("title") == "Hope");
    CHECK(doc.at("lyrics") == "");
    CHECK(doc.at("capo") == 0);
    CHECK(doc.at("songbooks") == "[]");
    CHECK(doc.at("theme_map").is_null());
    CHECK_FALSE(doc.contains("uid"));
}

TEST_CASE("A record that lacks fields is written, once it has the owner it cannot be without", "[db][sync][projection]")
{
    const RecordId service{"services", uid('1')};
    const RecordId row{"service_items", uid('1')};
    const RecordId sent{"signage_sends", uid('1')};
    const RecordId page{"web_pages", uid('1')};
    const RecordId output{"outputs", "left"};
    const RecordId misnamed{"outputs", "right"};
    Computer ada("ada");
    ada.create(service);
    ada.create(row, {{"item_type", "text"}});
    ada.create(sent);
    ada.create(page);
    ada.create(output);
    ada.create(misnamed, {{"data", R"({"id":"other","name":"Stage"})"}});
    ada.send();
    Library library;
    library.fold(ada.sent().back());
    library.check_shown();
    CHECK_FALSE(library.row(row));
    CHECK(library.row(service)->at("name") == "");
    // The schema's default is the time now, another on each computer.
    CHECK(library.row(service)->at("created_at").is_null());
    CHECK(library.row(service)->at("service_at").is_null());
    CHECK(library.row(sent)->at("send") == "");
    CHECK(library.row(page)->at("folder_id").is_null());
    CHECK(library.row(output)->at("data") == R"({"id":"left"})");
    CHECK(library.row(misnamed)->at("data") == R"({"id":"right","name":"Stage"})");

    ada.write(row, "service_id", service.key);
    ada.send();
    library.fold(ada.sent().back());
    library.check_shown();
    CHECK(library.row(row)->at("order_num") == 0);
}

TEST_CASE("A Bible's verses are written in their order, and again when that changes", "[db][sync][projection]")
{
    const RecordId bible{"bibles", uid('1')};
    const auto verses = [](const std::vector<std::string>& books) {
        json rows = json::array();
        for (const auto& book : books) {
            rows.push_back({book, 1, 1, "In the beginning"});
        }
        return json{{"columns", {"book", "chapter", "verse_num", "text"}}, {"rows", rows}};
    };
    Computer ada("ada");
    ada.create(bible, {{"name", "KJV"}, {"verses", verses({"Genesis", "Exodus"})}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    CHECK(db::read_record(library.db, bible.table, bible.key)->at("verses") == verses({"Genesis", "Exodus"}));

    ada.write(bible, "verses", verses({"Exodus", "Genesis"}));
    ada.send();
    CHECK(library.take(ada.sent().back()) == std::set<RecordId>{bible});
    CHECK(db::read_record(library.db, bible.table, bible.key)->at("verses") == verses({"Exodus", "Genesis"}));

    // Renamed, its verses are not looked at.
    const auto last = library.db.query_int64("SELECT max(id) FROM verses");
    ada.write(bible, "name", "King James");
    ada.send();
    library.take(ada.sent().back());
    CHECK(library.db.query_int64("SELECT max(id) FROM verses") == last);
}

TEST_CASE("Folders deleted go however deep they are", "[db][sync][projection]")
{
    const auto at = [](int depth) {
        const auto text = std::to_string(depth);
        return RecordId{"web_folders", std::string(32 - text.size(), '0') + text};
    };
    constexpr int k_deepest = 1100;
    Computer ada("ada");
    std::vector<RecordId> all;
    for (int depth = 1; depth <= k_deepest; ++depth) {
        ada.create(at(depth), {{"name", "Folder"}, {"parent_id", depth > 1 ? json(at(depth - 1).key) : json(nullptr)}});
        all.push_back(at(depth));
    }
    ada.send();
    ada.remove({all.begin(), all.end()});
    ada.send();
    Library library;
    library.take(ada.sent().front());
    CHECK(library.db.query_int64("SELECT count(*) FROM web_folders") == k_deepest);
    library.take(ada.sent().back());
    CHECK(library.db.query_int64("SELECT count(*) FROM web_folders") == 0);
}

TEST_CASE("What is left in a row stays, and the rest of it is written", "[db][sync][projection]")
{
    const RecordId song{"songs", uid('1')};
    const RecordId other{"songs", uid('2')};
    Computer ada("ada");
    ada.create(song, {{"title", "Hope"}, {"lyrics", "x"}});
    ada.create(other, {{"title", "Joy"}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.db.exec("UPDATE songs SET title = 'Hope, here' WHERE uid = '" + song.key + "'");

    ada.write(song, "title", "Hope 2");
    ada.write(song, "lyrics", "y");
    ada.write(other, "title", "Joy 2");
    ada.send();
    library.take(ada.sent().back(), {{song, {"title"}}});

    CHECK(library.row(song)->at("title") == "Hope, here");
    CHECK(library.row(song)->at("lyrics") == "y");
    CHECK(library.row(other)->at("title") == "Joy 2");
    // Only what is left is still to be sent.
    CHECK(db::marked_records(library.db) == std::vector<db::MarkedRecord>{song});

    // A row its user deleted stays gone, and one deleted elsewhere stays.
    library.db.exec("DELETE FROM songs WHERE uid = '" + other.key + "'");
    ada.write(other, "title", "Joy 3");
    ada.remove({song});
    ada.send();
    library.take(ada.sent().back(), {{song, {"title"}}, {other, {}}});
    CHECK(library.row(song)->at("title") == "Hope, here");
    CHECK_FALSE(library.row(other));
}

TEST_CASE("A row gone stays gone with what is in it", "[db][sync][projection]")
{
    const RecordId document{"freeform_items", uid('1')};
    Computer ada("ada");
    Computer ben("ben");
    ada.create(folder('1'), {{"name", "Folder"}});
    ada.create(document, {{"name", "Notes"}, {"folder_id", uid('1')}});
    ada.send();
    ben.take(ada);
    Library library;
    library.take(ada.sent().back());
    library.db.exec("DELETE FROM freeform_items");
    library.db.exec("DELETE FROM freeform_folders");
    ben.write(document, "name", "Notes 2");
    ben.send();
    library.take(ben.sent().back(), {{folder('1'), {}}});
    CHECK_FALSE(library.row(folder('1')));
    CHECK_FALSE(library.row(document));
}

TEST_CASE("The rows a record left is in stay with it, and nothing else of theirs", "[db][sync][projection]")
{
    const RecordId document{"freeform_items", uid('1')};
    const RecordId sibling{"freeform_items", uid('2')};
    Computer ada("ada");
    Computer ben("ben");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(document, {{"name", "Here"}, {"folder_id", uid('2')}});
    ada.create(sibling, {{"name", "Gone"}, {"folder_id", uid('2')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.db.exec("UPDATE freeform_items SET name = 'Edited' WHERE uid = '" + document.key + "'");

    ben.take(ada);
    ben.write(folder('2'), "name", "Inner 2");
    ben.send();
    ada.remove({folder('1')});
    ada.send();
    ada.take(ben);
    REQUIRE(ada.shows(folder('1')));  // the edit under it kept it
    ada.remove({folder('1')});
    ada.send();

    SECTION("the document is left")
    {
        library.take({ben.sent().back().front(), ada.sent()[1].front(), ada.sent()[2].front()}, {{document, {"name"}}});
        CHECK(library.row(document)->at("name") == "Edited");
        CHECK(library.row(folder('2'))->at("name") == "Inner 2");
        CHECK(library.row(folder('2'))->at("parent_id") == uid('1'));
        CHECK(library.row(folder('1')));
        CHECK_FALSE(library.row(sibling));
        CHECK(sync::read_placed(library.db)
              == sync::PlacedRows{{folder('1'), {{"parent_id", std::nullopt}}},
                                  {folder('2'), {{"parent_id", uid('1')}}}});
        CHECK(db::marked_records(library.db) == std::vector<db::MarkedRecord>{document});

        // No longer left, all of it goes.
        library.take({}, {}, {document});
        library.check_shown();
        CHECK(sync::read_placed(library.db).empty());
        CHECK(db::marked_records(library.db).empty());
    }
    SECTION("the folder deleted since")
    {
        library.take({ben.sent().back().front(), ada.sent()[1].front(), ada.sent()[2].front()}, {{document, {"name"}}});
        REQUIRE(test::delete_record(library.db, "freeform_folders", uid('1')));
        library.take({}, {{document, {"name"}}});
        CHECK(sync::read_placed(library.db).empty());
    }
    SECTION("the folder it is in too")
    {
        library.db.exec("UPDATE freeform_folders SET name = 'Mine' WHERE uid = '" + uid('2') + "'");
        library.take({ben.sent().back().front(), ada.sent()[1].front(), ada.sent()[2].front()},
                     {{document, {"name"}}, {folder('2'), {"name"}}});
        CHECK(library.row(folder('2'))->at("name") == "Mine");
        CHECK(library.row(folder('2'))->at("parent_id") == uid('1'));
        CHECK(library.row(folder('1')));
    }
}

TEST_CASE("A row kept for a record left in it is at the top when what it moved into was never here",
          "[db][sync][projection]")
{
    const RecordId document{"freeform_items", uid('1')};
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Folder"}});
    ada.create(document, {{"name", "Here"}, {"folder_id", uid('1')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());

    ada.create(folder('2'), {{"name", "New"}});
    ada.write(folder('1'), "parent_id", uid('2'));
    ada.send();
    ada.remove({folder('2')});
    ada.send();
    library.take({ada.sent()[1].front(), ada.sent()[2].front()}, {{document, {"name"}}});

    CHECK(library.row(document)->at("folder_id") == uid('1'));
    CHECK(library.row(folder('1'))->at("parent_id").is_null());
    CHECK_FALSE(library.row(folder('2')));
    CHECK(sync::read_placed(library.db) == sync::PlacedRows{{folder('1'), {{"parent_id", std::nullopt}}}});

    // Work in it that the delete knew nothing of brings all of that back.
    Computer ben("ben");
    ben.take(ada, 2);
    ben.write(folder('2'), "name", "New 2");
    ben.send();
    library.take(ben.sent().back());
    CHECK(library.row(folder('1'))->at("parent_id") == uid('2'));
    CHECK(sync::read_placed(library.db).empty());
}

TEST_CASE("Deleted folders that go round are cut above a record left in one", "[db][sync][projection]")
{
    const RecordId document{"freeform_items", uid('1')};
    const char in = GENERATE('1', '2');
    CAPTURE(in);
    Computer ada("ada");
    Computer ben("ben");
    ada.create(folder('1'), {{"name", "A"}});
    ada.create(folder('2'), {{"name", "B"}});
    ada.create(document, {{"name", "Here"}, {"folder_id", uid(in)}});
    ada.send();
    ben.take(ada);
    ada.write(folder('1'), "parent_id", uid('2'));
    ada.send();
    ben.write(folder('2'), "parent_id", uid('1'));
    ben.send();
    ada.take(ben);
    Library library;
    library.take(ada.sent()[0]);
    library.take(ada.sent()[1]);
    library.take(ben.sent().back());
    ada.remove({folder('1'), folder('2')});
    ada.send();
    library.take(ada.sent().back(), {{document, {"name"}}});

    REQUIRE_FALSE(library.view.shows(folder('1')));
    CHECK(library.row(document)->at("folder_id") == uid(in));
    CHECK(library.row(folder('1'))->at("parent_id").is_null());
    sync::PlacedRows placed{{folder('1'), {{"parent_id", std::nullopt}}}};
    if (in == '2') {
        placed[folder('2')] = {{"parent_id", uid('1')}};
    }
    CHECK(sync::read_placed(library.db) == placed);
    CHECK_FALSE(library.captured("zoe", {folder('1'), folder('2')}));
    // The other one stays only where it is above the document.
    const auto other = library.row(folder('2'));
    CHECK(other.has_value() == (in == '2'));
    CHECK((!other || other->at("parent_id") == uid('1')));
    CHECK(library.take({}, {{document, {"name"}}}).empty());

    library.take({}, {}, {document});
    library.check_shown();
}

TEST_CASE("What keeps a row is where its user has it, whatever kind of record that is", "[db][sync][projection]")
{
    const RecordId program{"signage_programs", uid('p')};
    const RecordId left_out{"signage_outputs", uid('1')};
    const RecordId chosen{"signage_outputs", uid('2')};
    const RecordId route{"signage_routes", program.key + "/machine/left"};
    Computer ada("ada");
    ada.create(program, {{"name", "Lobby"}});
    ada.create(left_out, {{"program_id", program.key}});
    ada.create(chosen, {{"program_id", program.key}});
    ada.create(route, {{"output_id", left_out.key}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    test::write_record(library.db, route.table, route.key, {{"output_id", chosen.key}});

    ada.remove({program});
    ada.send();
    library.take(ada.sent().back(), {{route, {"output_id"}}});
    CHECK(library.row(program));
    CHECK(library.row(chosen));
    CHECK(library.row(route)->at("output_id") == chosen.key);
    CHECK_FALSE(library.row(left_out));
    CHECK(sync::read_placed(library.db)
          == sync::PlacedRows{{chosen, {{"program_id", program.key}}}, {program, {}}});
    CHECK_FALSE(library.captured("zoe", {program, chosen}));
}

TEST_CASE("Each circle that rows left here would close is cut, at a folder just added too", "[db][sync][projection]")
{
    // Of each three, the first moves into one deleted here, so it stays in the
    // third; and the third goes into a new one in the first.
    const std::vector<std::string> circles{"123", "678"};
    Computer ada("ada");
    ada.create(folder('5'), {{"name", "Deleted here"}});
    for (const auto& in : circles) {
        ada.create(folder(in[2]), {{"name", "Third"}});
        ada.create(folder(in[0]), {{"name", "First"}, {"parent_id", uid(in[2])}});
    }
    ada.send();
    Library library;
    library.take(ada.sent().back());
    REQUIRE(test::delete_record(library.db, "freeform_folders", uid('5')));
    for (const auto& in : circles) {
        ada.write(folder(in[0]), "parent_id", uid('5'));
        ada.create(folder(in[1]), {{"name", "Second"}, {"parent_id", uid(in[0])}});
    }
    ada.send();
    for (const auto& in : circles) {
        ada.write(folder(in[2]), "parent_id", uid(in[1]));
    }
    ada.send();
    library.take({ada.sent()[1].front(), ada.sent()[2].front()}, {{folder('5'), {}}});

    for (const auto& in : circles) {
        CHECK(library.row(folder(in[0]))->at("parent_id") == uid(in[2]));
        CHECK(library.row(folder(in[1]))->at("parent_id").is_null());
        CHECK(library.row(folder(in[2]))->at("parent_id") == uid(in[1]));
    }
    CHECK(sync::read_placed(library.db)
          == sync::PlacedRows{{folder('2'), {{"parent_id", std::nullopt}}},
                              {folder('7'), {{"parent_id", std::nullopt}}}});
}

TEST_CASE("A record stays where it was when what it moved into is gone here", "[db][sync][projection]")
{
    const RecordId document{"freeform_items", uid('1')};
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Old"}});
    ada.create(folder('2'), {{"name", "New"}});
    ada.create(folder('3'), {{"name", "Moved"}, {"parent_id", uid('1')}});
    ada.create(document, {{"name", "Notes"}, {"folder_id", uid('3')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    library.db.exec("DELETE FROM freeform_folders WHERE uid = '" + uid('2') + "'");

    ada.write(folder('3'), "parent_id", uid('2'));
    ada.send();
    const auto move = ada.sent().back();
    ada.remove({folder('1')});
    ada.send();
    library.take({move.front(), ada.sent().back().front()}, {{folder('2'), {}}});

    CHECK_FALSE(library.row(folder('2')));
    CHECK(library.row(folder('1')));
    CHECK(library.row(folder('3'))->at("parent_id") == uid('1'));
    CHECK(library.row(document)->at("folder_id") == uid('3'));
    CHECK(db::marked_records(library.db) == std::vector<db::MarkedRecord>{folder('2')});
}

TEST_CASE("What went is said of every row, one a folder took with it too", "[db][sync][projection]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    ada.remove({folder('1')});
    ada.send();
    CHECK(library.take(ada.sent().back()) == std::set<RecordId>{folder('1'), folder('2')});
}

TEST_CASE("Work in the rows is written over when it is not left", "[db][sync][projection]")
{
    const auto song = [](char letter) { return RecordId{"songs", uid(letter)}; };
    const RecordId profile{"style_profiles", uid('1')};
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.create(song('2'), {{"title", "Joy"}});
    ada.create(profile, {{"name", "Default"}, {"data", json{{"songs", {{uid('2'), {{"main", "t1"}}}}}}.dump()}});
    ada.send();
    Library library;
    library.take(ada.sent().back());

    library.db.exec("UPDATE songs SET title = 'Edited' WHERE uid = '" + uid('1') + "'");
    library.db.exec("DELETE FROM songs WHERE uid = '" + uid('2') + "'");
    library.db.exec("INSERT INTO songs (title, lyrics, uid) VALUES ('Made here', 'x', '" + uid('3') + "')");
    const std::set<RecordId> edited{song('1'), song('2'), song('3')};
    std::set<RecordId> with_namer = edited;
    with_namer.insert(profile);
    CHECK(library.take({}, {}, edited) == with_namer);
    library.check_shown();
    CHECK(db::marked_records(library.db).empty());
}

TEST_CASE("The row of the library's own uid stays as this computer has it, whatever the files say",
          "[db][sync][projection]")
{
    const RecordId own{"library_meta", std::string(db::k_library_uid_key)};
    test::StateLibrary library;
    const auto before = library.row(own);
    REQUIRE(before);
    Computer ada("ada");
    const auto takes_sent = [&] {
        ada.send();
        CHECK_FALSE(library.take(ada.sent().back(), {}, {own}).contains(own));
        CHECK(library.row(own) == before);
    };
    ada.create({"songs", uid('1')}, {{"title", "Hope"}});
    takes_sent();
    ada.create(own, {{"value", uid('b')}});
    takes_sent();
    ada.write(own, "value", uid('c'));
    takes_sent();
    ada.remove({own});
    takes_sent();
    ada.create(own);
    takes_sent();

    // Not made where there is none, and its mark is the caller's to clear.
    library.db.exec("DELETE FROM library_meta");
    ada.write(own, "value", uid('d'));
    ada.send();
    library.take(ada.sent().back());
    CHECK_FALSE(library.row(own));
    CHECK(db::marked_records(library.db) == std::vector<db::MarkedRecord>{own});
}

TEST_CASE("A table marked as a whole stays marked while one record of it is left", "[db][sync][projection]")
{
    const RecordId left{"outputs", "left"};
    const RecordId right{"outputs", "right"};
    const auto named = [](const RecordId& id, const std::string& name) {
        return json{{"id", id.key}, {"name", name}}.dump();
    };
    Computer ada("ada");
    ada.create(left, {{"data", named(left, "Left")}});
    ada.create(right, {{"data", named(right, "Right")}});
    ada.send();
    Library library;
    library.take(ada.sent().back());
    CHECK(db::marked_records(library.db).empty());

    test::write_record(library.db, left.table, left.key, {{"data", named(left, "Mine")}});
    ada.write(left, "data", named(left, "Left 2"));
    ada.write(right, "data", named(right, "Right 2"));
    ada.send();
    library.take(ada.sent().back(), {{left, {"data"}}});
    CHECK(library.row(left)->at("data") == named(left, "Mine"));
    CHECK(library.row(right)->at("data") == named(right, "Right 2"));
    CHECK(db::marked_records(library.db) == std::vector{db::MarkedRecord{left.table, ""}});

    library.take({}, {}, {left});
    library.check_shown();
    CHECK(db::marked_records(library.db).empty());
}

TEST_CASE("What names a record that is no longer shown is without its name, though its row stays",
          "[db][sync][projection]")
{
    const RecordId song{"songs", uid('1')};
    const RecordId profile{"style_profiles", uid('1')};
    Computer ada("ada");
    ada.create(song, {{"title", "Hope"}});
    ada.create(profile, {{"name", "Default"}, {"data", json{{"songs", {{song.key, {{"main", "t1"}}}}}}.dump()}});
    ada.send();
    Library library;
    library.take(ada.sent().back());

    ada.remove({song});
    ada.send();
    library.take(ada.sent().back(), {{song, {"title"}}});
    CHECK(library.row(song));
    CHECK(json::parse(library.row(profile)->at("data").get<std::string>()).at("songs").empty());
}
