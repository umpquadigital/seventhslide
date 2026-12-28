// What a capture says of the rows its user left (sync/capture.hpp), and which
// rows it reads (sync/rows.hpp). That it says all of it, however the library
// was worked on, is test_sync_laws.cpp's.

#include "record_writes.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"

#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/rows.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::RecordId;
using test::Computer;
using test::uid;

namespace {

/// Zoe's library: what the others sent is in it, and she works in the rows.
struct Library : test::StateLibrary {
    explicit Library(const Computer& from)
    {
        joins();
        for (const auto& files : from.sent()) {
            take(files);
        }
    }

    /// Writes ``fields`` of the row ``id``, a new one or not.
    void write(const RecordId& id, const json& fields) { test::write_record(db, id.table, id.key, fields); }
    void remove(const RecordId& id) { REQUIRE(test::delete_record(db, id.table, id.key)); }

    /// What a capture says of her work; of ``all`` rows, or of those marked.
    std::optional<FileChanges> work(bool all = false)
    {
        return captured("zoe", all ? every_record(db, view) : records_to_compare(db, view));
    }
};

std::set<RecordId> records_in(const FileChanges& changes)
{
    std::set<RecordId> out;
    for (const auto& [id, change] : changes.records) {
        out.insert(id);
    }
    return out;
}

/// The records ``changes`` only touches.
std::set<RecordId> touched_in(const FileChanges& changes)
{
    std::set<RecordId> out;
    for (const auto& [id, change] : changes.records) {
        if (change.touched) {
            CHECK(change.fields.empty());
            out.insert(id);
        }
    }
    return out;
}

std::set<RecordId> deleted_in(const FileChanges& changes)
{
    std::set<RecordId> out;
    if (changes.deleted) {
        for (const auto& [id, ties] : changes.deleted->records) {
            out.insert(id);
        }
    }
    return out;
}

std::set<std::string> fields_in(const FileChanges& changes, const RecordId& id)
{
    std::set<std::string> out;
    for (const auto& [field, change] : changes.records.at(id).fields) {
        out.insert(field);
    }
    return out;
}

/// The JSON ``changes`` writes in ``field`` of ``id``.
json written(const FileChanges& changes, const RecordId& id, const std::string& field)
{
    return json::parse(changes.records.at(id).fields.at(field).value.get<std::string>());
}

RecordId folder(char letter)
{
    return {"freeform_folders", uid(letter)};
}
RecordId document(char letter)
{
    return {"freeform_items", uid(letter)};
}
RecordId song(char letter)
{
    return {"songs", uid(letter)};
}
RecordId album(char letter)
{
    return {"image_folders", uid(letter)};
}
RecordId filed(char in, const std::string& picture)
{
    return {"image_folder_items", uid(in) + "/" + picture};
}

const RecordId k_profile{"style_profiles", uid('p')};

/// A style profile's data, with a theme for each of ``songs``.
json themes_for(const std::vector<RecordId>& songs)
{
    json themes = json::object();
    for (const auto& id : songs) {
        themes[id.key] = {{"main", "t1"}};
    }
    return json{{"songs", themes}}.dump();
}

}  // namespace

TEST_CASE("Rows written as they were, or in other JSON, are no change", "[db][sync][capture]")
{
    const RecordId service{"services", uid('1')};
    const RecordId row{"service_items", uid('1')};
    Computer ada("ada");
    ada.create(service, {{"name", "Sabbath"}});
    ada.create(row, {{"service_id", service.key}, {"data", R"({"a":1,"b":2})"}});
    ada.send();
    Library library(ada);
    CHECK_FALSE(library.work());

    library.db.exec("UPDATE services SET name = 'Vespers'");
    library.db.exec("UPDATE services SET name = 'Sabbath'");
    library.db.exec(R"(UPDATE service_items SET data = '{"b": 2, "a": 1, "actions": []}')");
    REQUIRE(records_to_compare(library.db, library.view) == std::set{service, row});
    CHECK_FALSE(library.work());
}

TEST_CASE("An edit is the fields that differ, and touches all it is in", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(folder('3'), {{"name", "Other"}});
    ada.create(document('1'), {{"name", "Notes"}, {"folder_id", uid('2')}});
    ada.create(document('2'), {{"name", "Unmoved"}, {"folder_id", uid('2')}});
    ada.send();
    Library library(ada);

    library.write(document('1'), {{"name", "Notes 2"}});
    auto changes = library.work();
    REQUIRE(changes);
    CHECK(fields_in(*changes, document('1')) == std::set<std::string>{"name"});
    CHECK(touched_in(*changes) == std::set{folder('1'), folder('2')});
    CHECK_FALSE(changes->deleted);
    CHECK(changes->file == sync::FileId{"zoe", 1});
    CHECK(changes->last == 1);
    CHECK(changes->counter == library.state.greatest_counter + 1);
    CHECK(changes->seen == sync::FileCounts{{"ada", 1}});

    // A folder it is in that was worked on itself says so by that.
    library.write(folder('2'), {{"name", "Inner 2"}});
    changes = library.work();
    REQUIRE(changes);
    CHECK_FALSE(changes->records.at(folder('2')).touched);
    library.write(folder('2'), {{"name", "Inner"}});

    // Moved, it touches where it went and not where it was.
    library.write(document('1'), {{"name", "Notes"}, {"folder_id", uid('3')}});
    changes = library.work();
    REQUIRE(changes);
    CHECK(changes->records.at(document('1')).fields.at("folder_id").value == uid('3'));
    CHECK(touched_in(*changes) == std::set{folder('3')});
}

TEST_CASE("A record made holds every field, and one made again is a create too", "[db][sync][capture]")
{
    const RecordId font{"font_files", "lato.ttf"};
    Computer ada("ada");
    ada.create(font, {{"display_name", "Lato"}});
    ada.create(song('1'), {{"title", "Hope"}});
    ada.add_words(song('1'), "topics", {"faith", "joy"});
    ada.send();
    ada.remove({font, song('1')});
    ada.send();
    Library library(ada);
    REQUIRE_FALSE(library.row(font));

    library.write(font, {{"display_name", "Lato 2"}, {"family", "Lato"}, {"style", "Regular"}});
    library.write(song('1'), {{"title", "Hope"}, {"lyrics", "x"}, {"topics", R"(["joy","peace"])"}});
    const auto changes = library.work();
    REQUIRE(changes);
    REQUIRE(records_in(*changes) == std::set{font, song('1')});
    for (const auto& [id, change] : changes->records) {
        CHECK(change.created);
        std::set<std::string> said = fields_in(*changes, id);
        for (const auto& [field, words] : change.words) {
            said.insert(field);
        }
        CHECK(said == db::record_fields(library.db, id.table));
    }
    // All its words are, and those the state still has of the first one go.
    const auto& topics = changes->records.at(song('1')).words.at("topics");
    CHECK(topics.added == std::set<std::string>{"joy", "peace"});
    CHECK(topics.removed == std::map<std::string, sync::FileCounts>{{"faith", {{"ada", 1}}}});

    library.fold({*changes});
    library.check_shown();
    CHECK(library.row(song('1'))->at("topics") == R"(["joy","peace"])");
}

TEST_CASE("A delete is what went and all the state has in it, with what each was tied to", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(document('1'), {{"name", "Notes"}, {"folder_id", uid('2')}});
    ada.create(document('2'), {{"name", "Deleted before"}, {"folder_id", uid('2')}});
    ada.create(document('3'), {{"name", "Moved out"}, {"folder_id", uid('2')}});
    ada.create(folder('4'), {{"name", "Deleted before"}, {"parent_id", uid('2')}});
    ada.create(document('4'), {{"name", "With that"}, {"folder_id", uid('4')}});
    ada.send();
    ada.remove({document('2'), folder('4')});
    ada.send();
    Library library(ada);

    library.write(document('3'), {{"folder_id", uid('1')}});
    library.remove(document('1'));
    library.remove(folder('2'));
    const auto changes = library.work();
    REQUIRE(changes);
    REQUIRE(changes->deleted);
    CHECK(changes->deleted->first == changes->file);
    CHECK(changes->deleted->seen == changes->seen);
    CHECK(deleted_in(*changes)
          == std::set{folder('2'), document('1'), document('2'), folder('4'), document('4')});
    CHECK(changes->deleted->records.at(document('1')).owners == std::map<std::string, RecordId>{{"folder_id", folder('2')}});
    CHECK(changes->deleted->records.at(folder('2')).owners == std::map<std::string, RecordId>{{"parent_id", folder('1')}});
    // Moved, not made again; and what it was all in was worked on.
    CHECK(fields_in(*changes, document('3')) == std::set<std::string>{"folder_id"});
    CHECK_FALSE(changes->records.at(document('3')).created);
    CHECK(touched_in(*changes) == std::set{folder('1')});
}

TEST_CASE("What a delete cleared in other rows is not said", "[db][sync][capture]")
{
    const RecordId active{"app_settings", "active_profile_id"};
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.create(song('2'), {{"title", "Joy"}});
    ada.create(k_profile, {{"name", "Default"}, {"data", themes_for({song('1'), song('2')})}});
    ada.create(active, {{"value", json(k_profile.key).dump()}});
    ada.send();

    SECTION("a song, and the profile saved without it")
    {
        Library library(ada);
        library.remove(song('1'));
        library.write(k_profile, {{"data", themes_for({song('2')})}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(deleted_in(*changes) == std::set{song('1')});
        CHECK(records_in(*changes).empty());
    }
    SECTION("a profile, which names its songs and is the active one")
    {
        Library library(ada);
        library.remove(k_profile);
        const auto changes = library.work(true);
        REQUIRE(changes);
        CHECK(deleted_in(*changes) == std::set{k_profile});
        CHECK(changes->deleted->records.at(k_profile).names == std::set{song('1'), song('2')});
        CHECK(records_in(*changes).empty());
    }
    SECTION("a profile given a theme for a song that then went")
    {
        ada.create(song('3'), {{"title", "Peace"}});
        ada.send();
        Library library(ada);
        library.write(k_profile, {{"data", themes_for({song('1'), song('2'), song('3')})}});
        library.remove(song('3'));
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(records_in(*changes).empty());
    }
}

TEST_CASE("A reference that is hidden is put back where it was", "[db][sync][capture]")
{
    const RecordId service{"services", uid('9')};
    const auto row = [](char letter) { return RecordId{"service_items", uid(letter)}; };
    // The rows its actions play, in order; "-" is one that clears a stack.
    const auto plays = [&row](const std::string& letters, const std::string& note = {}) {
        json actions = json::array();
        for (const auto letter : letters) {
            actions.push_back(letter == '-' ? json{{"clear", "main"}} : json{{"play", row(letter).key}});
        }
        return json{{"actions", actions}, {"note", note}}.dump();
    };
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.create(song('2'), {{"title", "Joy"}});
    ada.create(k_profile, {{"name", "Default"}, {"data", themes_for({song('1')})}});
    ada.create(service, {{"name", "Sabbath"}});
    for (const auto letter : {'1', '2', '3', '4'}) {
        ada.create(row(letter), {{"service_id", service.key}, {"data", "{}"}});
    }
    ada.write(row('1'), "data", plays("234"));
    ada.send();
    ada.remove({song('1'), row('3')});
    ada.send();
    Library library(ada);
    REQUIRE(json::parse(library.row(k_profile)->at("data").get<std::string>()).at("songs").empty());

    SECTION("a key beside another")
    {
        library.write(k_profile, {{"data", themes_for({song('2')})}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, k_profile, "data") == json::parse(themes_for({song('1'), song('2')}).get<std::string>()));
        // Named here for the first time, the other is used; the hidden is not.
        CHECK(touched_in(*changes) == std::set{song('2')});
    }
    SECTION("an entry of a list, after the one before it")
    {
        library.write(row('1'), {{"data", plays("24", "slow")}});
        auto changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("234", "slow")));
        CHECK(touched_in(*changes) == std::set{service});

        library.write(row('1'), {{"data", plays("42")}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("423")));
    }
    SECTION("a row played twice, among others and a stack cleared")
    {
        ada.write(row('1'), "data", plays("2-3233"));
        ada.send();
        library.take(ada.sent().back());
        CHECK(json::parse(library.row(row('1'))->at("data").get<std::string>()) == json::parse(plays("2-2")));

        library.write(row('1'), {{"data", plays("2-2", "slow")}});
        auto changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("2-3233", "slow")));

        // Each after the nearest one before it that is still there.
        library.write(row('1'), {{"data", plays("2")}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("2333")));
        library.write(row('1'), {{"data", plays("4-")}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("4-333")));
    }
    SECTION("a list the app left out as it emptied")
    {
        library.write(row('1'), {{"data", R"({"note":"none"})"}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(written(*changes, row('1'), "data") == json::parse(plays("3", "none")));
    }
}

TEST_CASE("Words are added, removed and put in order each on its own", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.add_words(song('1'), "topics", {"faith", "joy"});
    ada.order_words(song('1'), "topics", {"joy", "faith"});
    ada.send();
    Library library(ada);
    REQUIRE(library.row(song('1'))->at("topics") == R"(["joy","faith"])");

    library.write(song('1'), {{"topics", R"(["faith", "joy"])"}});
    auto changes = library.work();
    REQUIRE(changes);
    CHECK(fields_in(*changes, song('1')).empty());
    auto topics = changes->records.at(song('1')).words.at("topics");
    CHECK(topics.added.empty());
    CHECK(topics.removed.empty());
    CHECK(topics.order == std::vector<std::string>{"faith", "joy"});

    library.write(song('1'), {{"topics", R"(["faith","peace"])"}});
    changes = library.work();
    REQUIRE(changes);
    topics = changes->records.at(song('1')).words.at("topics");
    CHECK(topics.added == std::set<std::string>{"peace"});
    CHECK(topics.removed == std::map<std::string, sync::FileCounts>{{"joy", {{"ada", 1}}}});
    CHECK(topics.order == std::vector<std::string>{"faith", "peace"});
}

TEST_CASE("An edit of very many words is told in one pass", "[db][sync][capture]")
{
    // Looked through for each word, a list this long takes many minutes.
    constexpr int k_words = 300000;
    std::set<std::string> words;
    for (int i = 0; i < k_words; ++i) {
        words.insert(std::to_string(i));
    }
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.add_words(song('1'), "topics", words);
    ada.send();
    Library library(ada);
    const auto first = *words.begin();
    words.erase(words.begin());
    library.write(song('1'), {{"topics", json(words).dump()}});
    const auto start = std::chrono::steady_clock::now();
    const auto changes = library.work();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::minutes(1));
    REQUIRE(changes);
    const auto& topics = changes->records.at(song('1')).words.at("topics");
    CHECK(topics.added.empty());
    CHECK(topics.removed == std::map<std::string, sync::FileCounts>{{first, {{"ada", 1}}}});
}

TEST_CASE("A picture filed in another album is no work on the one it left", "[db][sync][capture]")
{
    const RecordId one{"image_files", "one.png"};
    Computer ada("ada");
    ada.create(one, {{"display_name", "One"}});
    ada.create(album('1'), {{"name", "From"}});
    ada.create(album('2'), {{"name", "To"}});
    ada.create(filed('1', "one.png"));
    ada.send();
    Library library(ada);

    library.remove(filed('1', "one.png"));
    auto changes = library.work();
    REQUIRE(changes);
    CHECK(changes->deleted->records.at(filed('1', "one.png")).names == std::set{one});
    CHECK(touched_in(*changes) == std::set{album('1')});

    library.write(filed('2', "one.png"), {{"sort_order", 0}});
    changes = library.work();
    REQUIRE(changes);
    CHECK(deleted_in(*changes) == std::set{filed('1', "one.png")});
    CHECK(changes->records.at(filed('2', "one.png")).created);
    CHECK(touched_in(*changes) == std::set{album('2'), one});
}

TEST_CASE("An album a picture is taken out of was worked on, whatever else is filed", "[db][sync][capture]")
{
    Computer ada("ada");
    for (const auto* picture : {"one.png", "two.png"}) {
        ada.create({"image_files", picture}, {{"display_name", picture}});
    }
    ada.create(album('3'), {{"name", "Top"}});
    ada.create(album('1'), {{"name", "From"}, {"parent_id", uid('3')}});
    ada.create(album('2'), {{"name", "To"}});
    ada.create(filed('1', "one.png"));
    ada.create(filed('1', "two.png"));
    ada.create(filed('2', "two.png"));
    ada.send();
    Library library(ada);

    SECTION("one moved, another only taken out")
    {
        library.remove(filed('1', "one.png"));
        library.write(filed('2', "one.png"), {{"sort_order", 0}});
        library.remove(filed('1', "two.png"));
    }
    SECTION("moved to where it was already")
    {
        library.remove(filed('1', "two.png"));
    }
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(touched_in(*changes).contains(album('1')));
    CHECK(touched_in(*changes).contains(album('3')));
}

TEST_CASE("A program a route is taken out of was worked on, though another got one", "[db][sync][capture]")
{
    const auto program = [](char letter) { return RecordId{"signage_programs", uid(letter)}; };
    const auto output = [](char letter) { return RecordId{"signage_outputs", uid(letter)}; };
    const auto route = [](char in) { return RecordId{"signage_routes", uid(in) + "/machine/left"}; };
    Computer ada("ada");
    for (const auto letter : {'1', '2'}) {
        ada.create(program(letter), {{"name", "Lobby"}});
        ada.create(output(letter), {{"program_id", uid(letter)}});
    }
    ada.create(route('1'), {{"output_id", uid('1')}});
    ada.send();
    Library library(ada);
    library.remove(route('1'));
    library.write(route('2'), {{"output_id", uid('2')}});
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(touched_in(*changes) == std::set{program('1'), program('2'), output('1'), output('2')});
}

TEST_CASE("A profile made the active one is used", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(k_profile, {{"name", "Default"}});
    ada.send();
    Library library(ada);
    library.write({"app_settings", "active_profile_id"}, {{"value", json(k_profile.key).dump()}});
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(touched_in(*changes) == std::set{k_profile});
}

TEST_CASE("The media files a record newly names are used, and those of one deleted are its names", "[db][sync][capture]")
{
    const RecordId service{"services", uid('9')};
    const RecordId row{"service_items", uid('1')};
    const auto shows = [](const std::string& picture) { return json{{"filename", picture}}.dump(); };
    Computer ada("ada");
    for (const auto* picture : {"one.png", "two.png"}) {
        ada.create({"image_files", picture}, {{"display_name", picture}});
    }
    ada.create(service, {{"name", "Sabbath"}});
    ada.create(row, {{"service_id", service.key}, {"item_type", "image"}, {"data", shows("one.png")}});
    ada.send();
    Library library(ada);
    library.write(row, {{"data", shows("two.png")}});
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(touched_in(*changes) == std::set{service, RecordId{"image_files", "two.png"}});

    library.remove(row);
    const auto deleted = library.work();
    REQUIRE(deleted);
    CHECK(deleted->deleted->records.at(row).names == std::set{RecordId{"image_files", "one.png"}});
}

TEST_CASE("The media files a record owns are said when it did not own them", "[db][sync][capture]")
{
    const RecordId picture{"image_files", "one.png"};
    const auto files_in = [](const FileChanges& changes) {
        std::set<std::string> out;
        for (const auto& file : changes.media) {
            out.insert(file.path);
        }
        CHECK(out.size() == changes.media.size());
        return out;
    };
    // A document shows its own pictures by where they are kept.
    const auto shows = [](const std::vector<std::string>& pictures) {
        json urls = json::array();
        for (const auto& name : pictures) {
            urls.push_back("/static/freeform_media/" + document('1').key + "/" + name);
        }
        return json{{"background", urls}}.dump();
    };
    const auto own = [](const std::string& name) { return "freeform_media/" + document('1').key + "/" + name; };
    Computer ada("ada");
    ada.create(document('1'), {{"name", "Notes"}, {"document", shows({"a.png"})}});
    ada.send();
    Library library(ada);
    SECTION("made")
    {
        library.write(picture, {{"display_name", "One"}});
        library.write(document('2'), {{"name", "Copy"}, {"document", shows({"a.png", "b.png"})}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(files_in(*changes) == std::set<std::string>{"images/one.png", own("a.png"), own("b.png")});
    }
    SECTION("changed")
    {
        library.write(document('1'), {{"document", shows({"a.png", "b.png"})}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(files_in(*changes) == std::set{own("b.png")});
    }
    SECTION("changed in what names none, or less")
    {
        library.write(document('1'), {{"name", "Other"}, {"document", shows({})}});
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(changes->media.empty());
    }
    SECTION("deleted")
    {
        library.remove(document('1'));
        const auto changes = library.work();
        REQUIRE(changes);
        CHECK(changes->media.empty());
    }
}

TEST_CASE("A folder shown at the top of a circle stays there when its user opens it", "[db][sync][capture]")
{
    Computer ada("ada");
    Computer ben("ben");
    ada.create(folder('1'), {{"name", "A"}});
    ada.create(folder('2'), {{"name", "B"}});
    ada.create(document('1'), {{"name", "In A"}, {"folder_id", uid('1')}});
    ada.send();
    ben.take(ada);
    ada.write(folder('1'), "parent_id", uid('2'));
    ada.send();
    ben.write(folder('2'), "parent_id", uid('1'));
    ben.send();
    ada.take(ben);
    Library library(ada);
    library.take(ben.sent().back());
    REQUIRE(library.view.records.at(folder('1')).cut_from == uid('2'));
    REQUIRE(library.row(folder('2'))->at("parent_id") == uid('1'));
    // As a library just opened has its state: with no more than was asked of it.
    library.state = library.storage.load();

    std::optional<FileChanges> changes;
    SECTION("moving the other out of it")
    {
        library.write(folder('2'), {{"parent_id", nullptr}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(records_in(*changes) == std::set{folder('1'), folder('2')});
    }
    SECTION("deleting the other")
    {
        library.remove(folder('2'));
        changes = library.work();
        REQUIRE(changes);
        CHECK(deleted_in(*changes) == std::set{folder('2')});
    }
    const auto& cut = changes->records.at(folder('1'));
    CHECK(cut.fields.at("parent_id").value.is_null());
    CHECK(cut.fields.at("parent_id").cut);
    library.fold({*changes});
    CHECK(library.row(folder('1'))->at("parent_id").is_null());
    CHECK(library.row(document('1')));
}

TEST_CASE("Other work in a circle leaves its cut unsaid", "[db][sync][capture]")
{
    Computer ada("ada");
    Computer ben("ben");
    ada.create(folder('1'), {{"name", "A"}});
    ada.create(folder('2'), {{"name", "B"}});
    ada.send();
    ben.take(ada);
    ada.write(folder('1'), "parent_id", uid('2'));
    ada.send();
    ben.write(folder('2'), "parent_id", uid('1'));
    ben.send();
    Library library(ada);
    library.take(ben.sent().back());
    CHECK_FALSE(library.work());

    library.write(folder('2'), {{"name", "B 2"}});
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(records_in(*changes) == std::set{folder('1'), folder('2')});
    CHECK(changes->records.at(folder('1')).fields.empty());
}

TEST_CASE("A record that only the work itself hides is not made again", "[db][sync][capture]")
{
    Computer ada("ada");
    Computer ben("ben");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.create(k_profile, {{"name", "Default"}, {"data", themes_for({song('1')})}});
    ada.send();
    ben.take(ada);
    ada.remove({song('1'), k_profile});
    ada.send();
    ben.write(k_profile, "name", "Mine");
    ben.send();
    Library library(ada);
    library.take(ben.sent().back());
    // The edit brought the profile back, and the profile its song.
    REQUIRE(library.row(song('1')));

    library.remove(k_profile);
    auto changes = library.work(true);
    REQUIRE(changes);
    CHECK(deleted_in(*changes) == std::set{k_profile});
    CHECK(records_in(*changes).empty());

    SECTION("it goes")
    {
        library.fold({*changes});
        CHECK_FALSE(library.row(song('1')));
        library.check_shown();
    }
    SECTION("edited too, it stays")
    {
        library.write(song('1'), {{"title", "Hope 2"}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(fields_in(*changes, song('1')) == std::set<std::string>{"title"});
        library.fold({*changes});
        CHECK(library.row(song('1')));
        library.check_shown();
    }
}

TEST_CASE("A row kept for a record left in it is written, not made", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Folder"}});
    ada.create(document('1'), {{"name", "Here"}, {"folder_id", uid('1')}});
    ada.send();
    Library library(ada);
    ada.create(folder('2'), {{"name", "Never here"}});
    ada.write(folder('1'), "parent_id", uid('2'));
    ada.send();
    ada.remove({folder('2')});
    ada.send();
    library.take({ada.sent()[1].front(), ada.sent()[2].front()}, {{document('1'), {"name"}}});
    REQUIRE(library.row(folder('1')));
    REQUIRE_FALSE(library.view.shows(folder('1')));

    // Nothing of the folder's is said for being here, or for being at the top
    // as what it was in is not.
    CHECK_FALSE(library.captured("zoe", {folder('1')}));

    library.write(folder('1'), {{"name", "Folder 2"}});
    const auto changes = library.captured("zoe", {folder('1')});
    REQUIRE(changes);
    CHECK_FALSE(changes->records.at(folder('1')).created);
    CHECK(fields_in(*changes, folder('1')) == std::set<std::string>{"name"});

    // Work in it is work in the folder, which is at the top here.
    library.write(document('1'), {{"name", "Here 2"}});
    const auto inside = library.captured("zoe", {document('1')}, {document('1')});
    REQUIRE(inside);
    CHECK(fields_in(*inside, document('1')) == std::set<std::string>{"name"});
    CHECK(touched_in(*inside) == std::set{folder('1')});
}

TEST_CASE("A row kept that its user moves to the top is moved", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Top"}});
    ada.create(folder('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(document('1'), {{"name", "Here"}, {"folder_id", uid('2')}});
    ada.send();
    Library library(ada);
    ada.remove({folder('1')});
    ada.send();
    library.take(ada.sent().back(), {{document('1'), {"name"}}});
    REQUIRE(library.row(folder('2'))->at("parent_id") == uid('1'));

    // It is, whether or not the folder it was in goes too, or the rows were
    // written since with the move left in them.
    library.write(folder('2'), {{"parent_id", nullptr}});
    SECTION("moved") {}
    SECTION("and what it was in deleted")
    {
        library.remove(folder('1'));
    }
    SECTION("and the rows written since")
    {
        library.remove(folder('1'));
        library.take({}, {{document('1'), {"name"}}, {folder('2'), {"parent_id"}}, {folder('1'), {}}});
        CHECK(sync::read_placed(library.db) == sync::PlacedRows{{folder('2'), {}}});
    }
    const auto changes = library.captured("zoe", {folder('1'), folder('2')});
    REQUIRE(changes);
    CHECK_FALSE(changes->deleted);
    CHECK(records_in(*changes) == std::set{folder('2')});
    CHECK(changes->records.at(folder('2')).fields.at("parent_id").value.is_null());
    CHECK_FALSE(changes->records.at(folder('2')).created);
}

TEST_CASE("A folder deleted elsewhere, kept for a record since moved out, stays deleted though renamed and back",
          "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Kept"}});
    ada.create(folder('2'), {{"name", "Other"}});
    ada.create(document('1'), {{"name", "Here"}, {"folder_id", uid('1')}});
    ada.send();
    Library library(ada);
    library.write(document('1'), {{"name", "Too large to send"}});
    ada.remove({folder('1')});
    ada.send();
    library.take(ada.sent().back(), {{document('1'), {"name"}}});
    REQUIRE(library.row(folder('1')));

    library.write(document('1'), {{"folder_id", uid('2')}});
    library.write(folder('1'), {{"name", "Renamed"}});
    library.write(folder('1'), {{"name", "Kept"}});
    CHECK_FALSE(library.captured("zoe", {folder('1')}));

    library.take({}, {{document('1'), {"name", "folder_id"}}});
    CHECK_FALSE(library.row(folder('1')));
    CHECK(library.row(document('1'))->at("folder_id") == uid('2'));
    CHECK(sync::read_placed(library.db).empty());
}

TEST_CASE("A row kept and worked on is written, not made, though nothing it was kept for is in it",
          "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(folder('1'), {{"name", "Kept"}});
    ada.create(folder('2'), {{"name", "Other"}});
    ada.create(document('1'), {{"name", "Here"}, {"folder_id", uid('1')}});
    ada.create(document('2'), {{"name", "Deleted with it"}, {"folder_id", uid('1')}});
    ada.send();
    Library library(ada);
    ada.remove({folder('1')});
    ada.send();
    library.take(ada.sent().back(), {{document('1'), {"name"}}});

    library.write(folder('1'), {{"name", "Renamed"}});
    library.write(document('1'), {{"folder_id", uid('2')}});
    library.take({}, {{folder('1'), {"name"}}, {document('1'), {"name", "folder_id"}}});
    CHECK(sync::read_placed(library.db) == sync::PlacedRows{{folder('1'), {{"parent_id", std::nullopt}}}});
    const auto changes = library.captured("zoe", {folder('1'), document('1')});
    REQUIRE(changes);
    CHECK_FALSE(changes->records.at(folder('1')).created);
    CHECK(fields_in(*changes, folder('1')) == std::set<std::string>{"name"});

    // The edit brings back all that was deleted with it.
    library.fold({*changes});
    library.check_shown();
    CHECK(library.row(document('2')));
}

TEST_CASE("A folder cut as a record left here would close a circle is where the state has it once that is sent",
          "[db][sync][capture]")
{
    // Elsewhere 1 went from 2 into 3, then 2 into 1. Here 3 is deleted, so 1
    // stays in 2.
    Computer ada("ada");
    for (const char letter : {'2', '3'}) {
        ada.create(folder(letter), {{"name", "Folder"}});
    }
    ada.create(folder('1'), {{"name", "Folder"}, {"parent_id", uid('2')}});
    ada.send();
    Library library(ada);
    ada.write(folder('1'), "parent_id", uid('3'));
    ada.send();
    ada.write(folder('2'), "parent_id", uid('1'));
    ada.send();
    library.remove(folder('3'));
    library.take({ada.sent()[1].front(), ada.sent()[2].front()}, {{folder('3'), {}}});
    REQUIRE(library.row(folder('1'))->at("parent_id") == uid('2'));
    REQUIRE(library.row(folder('2'))->at("parent_id").is_null());
    REQUIRE(sync::read_placed(library.db) == sync::PlacedRows{{folder('2'), {{"parent_id", std::nullopt}}}});

    std::optional<FileChanges> changes;
    SECTION("nothing done since")
    {
        changes = library.work();
        REQUIRE(changes);
        CHECK(changes->records.at(folder('1')).fields.at("parent_id").value == uid('2'));
        CHECK(changes->records.at(folder('2')).fields.empty());
        library.fold({*changes});
        // The state now has the two in each other, and cuts the other one.
        CHECK(library.row(folder('1'))->at("parent_id").is_null());
        CHECK(library.row(folder('2'))->at("parent_id") == uid('1'));
    }
    SECTION("the one cut renamed")
    {
        library.write(folder('2'), {{"name", "Renamed"}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(fields_in(*changes, folder('2')) == std::set<std::string>{"name"});
        library.fold({*changes});
    }
    SECTION("the one cut moved")
    {
        library.write({"freeform_folders", uid('4')}, {{"name", "New"}});
        library.write(folder('2'), {{"parent_id", uid('4')}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(changes->records.at(folder('2')).fields.at("parent_id").value == uid('4'));
        library.fold({*changes});
        CHECK(library.row(folder('1'))->at("parent_id") == uid('2'));
    }
    SECTION("the other moved out of it")
    {
        library.write(folder('1'), {{"parent_id", nullptr}});
        changes = library.work();
        REQUIRE(changes);
        CHECK(changes->records.at(folder('2')).fields.at("parent_id").cut);
        library.fold({*changes});
        CHECK(library.row(folder('2'))->at("parent_id").is_null());
    }
    SECTION("the other deleted")
    {
        library.remove(folder('1'));
        changes = library.work();
        REQUIRE(changes);
        CHECK(deleted_in(*changes) == std::set{folder('1'), folder('3')});
        library.fold({*changes});
        CHECK(library.row(folder('2'))->at("parent_id").is_null());
    }
    library.check_shown();
    CHECK(sync::read_placed(library.db).empty());
    CHECK_FALSE(library.work(true));
}

TEST_CASE("A row that was hidden as it was edited is written, not made", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}});
    ada.send();
    Library library(ada);
    library.write(song('1'), {{"title", "Hope 2"}});
    ada.remove({song('1')});
    ada.send();
    library.take(ada.sent().back(), {{song('1'), {"title"}}});

    const auto changes = library.captured("zoe", {song('1')}, {song('1')});
    REQUIRE(changes);
    CHECK_FALSE(changes->records.at(song('1')).created);
    CHECK(fields_in(*changes, song('1')) == std::set<std::string>{"title"});
    library.fold({*changes});
    library.check_shown();
}

TEST_CASE("The rows looked at are those marked, and all that was in one that is gone", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create({"image_files", "one.png"}, {{"display_name", "One"}});
    ada.create(album('1'), {{"name", "Top"}});
    ada.create(album('2'), {{"name", "Inner"}, {"parent_id", uid('1')}});
    ada.create(album('3'), {{"name", "Other"}});
    ada.create(filed('2', "one.png"));
    for (const auto* output : {"left", "right"}) {
        ada.create({"outputs", output}, {{"data", json{{"id", output}}.dump()}});
    }
    ada.send();
    Library library(ada);
    CHECK(records_to_compare(library.db, library.view).empty());
    library.write(album('1'), {{"name", "Top 2"}});
    CHECK(records_to_compare(library.db, library.view) == std::set{album('1')});

    // SQLite takes what is in it, and says nothing of that.
    library.remove(album('1'));
    CHECK(records_to_compare(library.db, library.view) == std::set{album('1'), album('2'), filed('2', "one.png")});
    // One output's row stands for all of them.
    library.db.exec("DELETE FROM outputs WHERE data LIKE '%left%'");
    const auto compared = records_to_compare(library.db, library.view);
    CHECK(compared.contains({"outputs", "left"}));
    CHECK(compared.contains({"outputs", "right"}));
    CHECK_FALSE(compared.contains(album('3')));
    CHECK(every_record(library.db, library.view).contains(album('3')));

    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(deleted_in(*changes)
          == std::set<RecordId>{album('1'), album('2'), filed('2', "one.png"), {"outputs", "left"}});
}

TEST_CASE("Work in several files is the same work", "[db][sync][capture]")
{
    Computer ada("ada");
    for (const auto letter : {'1', '2', '3', '4', '5', '6'}) {
        ada.create(document(letter), {{"name", std::string(200, letter)}});
    }
    ada.send();
    Library library(ada);
    for (const auto letter : {'1', '2', '3'}) {
        library.remove(document(letter));
    }
    for (const auto letter : {'4', '5', '6'}) {
        library.write(document(letter), {{"name", std::string(300, letter)}});
    }
    const auto changes = library.work();
    REQUIRE(changes);
    CHECK(split(*changes, 1'000'000).size() == 1);

    // Room for one record in each.
    const auto files = split(*changes, 60);
    REQUIRE(files.size() == 6);
    std::set<RecordId> deleted;
    std::set<RecordId> worked_on;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        CHECK(file.file == sync::FileId{"zoe", static_cast<std::int64_t>(i) + 1});
        CHECK(file.counter == changes->counter + static_cast<std::int64_t>(i));
        CHECK(file.last == 6);
        CHECK(file.seen == changes->seen);
        CHECK(deleted_in(file).size() + records_in(file).size() == 1);
        if (file.deleted) {
            CHECK(file.deleted->first == changes->file);
            CHECK(file.deleted->part == static_cast<int>(i) + 1);
            CHECK(file.deleted->parts == 3);
        }
        deleted.merge(deleted_in(file));
        worked_on.merge(records_in(file));
    }
    CHECK(deleted == deleted_in(*changes));
    CHECK(worked_on == records_in(*changes));

    library.fold(files);
    library.check_shown();
    CHECK_FALSE(library.row(document('1')));
    CHECK(library.row(document('4'))->at("name") == std::string(300, '4'));
}

TEST_CASE("A song with no verse order says nothing of it", "[db][sync][capture]")
{
    Computer ada("ada");
    ada.create(song('1'), {{"title", "Hope"}, {"lyrics", "x"}, {"verse_order", nullptr}});
    ada.create(k_profile, {{"name", "Default"}, {"data", themes_for({song('1')})}});
    ada.send();
    Library library(ada);
    CHECK(library.row(song('1'))->at("verse_order").is_null());
    CHECK_FALSE(library.work(true));
}
