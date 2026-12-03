// What a library item becomes as a signage program's entry
// (signage::copy_for_program): a copy of its own, of each kind.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/signage/copy.hpp>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::model::OutputConfig;
using seventhslide::signage::copy_for_program;

namespace {

OutputConfig output(std::string id, std::string name, int width, int height)
{
    OutputConfig oc;
    oc.id = std::move(id);
    oc.name = std::move(name);
    oc.canvas_width = width;
    oc.canvas_height = height;
    return oc;
}

/// The library's: Main at 16:9, Foldback at 4:3.
std::vector<OutputConfig> library_outputs()
{
    return {output("main", "Main", 1920, 1080), output("foldback", "Foldback", 1024, 768)};
}

/// A program's output of its own, named ``name``.
OutputConfig program_output(std::string name, int width, int height)
{
    return output(seventhslide::model::new_program_output_id(), std::move(name), width, height);
}

/// ``data`` copied for a program with ``outputs``; it must copy.
json copied(std::string_view type, json data, const std::vector<OutputConfig>& outputs = {},
            const json& fades = json::object())
{
    auto copy = copy_for_program(type, std::move(data), library_outputs(),
                                 outputs.empty() ? std::vector{program_output("Lobby", 1920, 1080)}
                                                 : outputs,
                                 fades);
    INFO(copy.refusal);
    REQUIRE(copy.data);
    CHECK(copy.refusal.empty());
    return *copy.data;
}

/// What the library's rows give every kind of item, beside what plays.
json with_library_fields(json data)
{
    data["stack_id"] = "lyrics";
    data["also_play"] = json::array({4, 5});
    data["theme_map"] = {{"main", {{"song", "t1"}}}};
    return data;
}

}  // namespace

TEST_CASE("A song's copy keeps its words and leaves the library's behind", "[signage][copy]")
{
    seventhslide::model::Song song;
    song.title = "Amazing Grace";
    song.lyrics = "[V1]\nline";
    song.verse_order = "v1";
    auto data = with_library_fields(seventhslide::db::song_to_service_snapshot(song, true));
    data["song_id"] = 12;
    const auto copy = copied("song", data);
    CHECK(copy.at("title") == "Amazing Grace");
    CHECK(copy.at("lyrics") == "[V1]\nline");
    CHECK(copy.at("verse_order") == "v1");
    for (const char* gone : {"song_id", "user_modified", "stack_id", "also_play", "theme_map"}) {
        INFO(gone);
        CHECK_FALSE(copy.contains(gone));
    }
}

TEST_CASE("A passage's copy keeps its version and verses", "[signage][copy]")
{
    seventhslide::model::BiblePassage passage;
    passage.bible_id = 3;
    passage.book = "John";
    passage.chapter = 3;
    passage.verse_start = 16;
    passage.verse_end = 17;
    passage.version = "KJV";
    passage.verses = {{16, "For God so loved"}, {17, "For God sent not"}};
    passage.theme_map = {{"main", {{"bible", "t1"}}}};
    const auto copy = copied("bible", with_library_fields(passage.to_json()));
    CHECK_FALSE(copy.contains("bible_id"));
    CHECK_FALSE(copy.contains("theme_map"));
    const auto read = seventhslide::model::BiblePassage::from_json(copy);
    CHECK_FALSE(read.bible_id);
    CHECK(read.version == "KJV");
    CHECK(read.verses == passage.verses);
    CHECK(read.book == "John");
}

TEST_CASE("Pictures, a folder of them, video, web pages and live sources copy what they show",
          "[signage][copy]")
{
    const auto image = copied("image", with_library_fields(
                                           seventhslide::model::image_item_data("ab12.png", "Lilies")));
    CHECK(image == seventhslide::model::image_item_data("ab12.png", "Lilies"));

    // A folder's copy is its pictures, not the library's folder.
    const auto folder = copied("image_folder", {{"folder_id", 2},
                                                {"folder_name", "Easter"},
                                                {"images", json::array({"a.png", "b.png"})}});
    CHECK(folder == json{{"folder_name", "Easter"}, {"images", json::array({"a.png", "b.png"})}});

    // How it plays is the entry's speed.
    const auto video = copied("video", seventhslide::model::playback_item_data("cd34.mp4", "Intro", true));
    CHECK(video == json{{"filename", "cd34.mp4"}, {"title", "Intro"}});

    seventhslide::model::WebPage page;
    page.id = 9;
    page.name = "Countdown";
    page.url = "https://example.com/countdown";
    const auto web = copied("web", seventhslide::model::web_item_data(page));
    CHECK_FALSE(web.contains("page_id"));
    CHECK(web.at("url") == "https://example.com/countdown");

    seventhslide::model::LiveSource source;
    source.kind = "ndi";
    source.name = "Stage camera";
    const auto live = copied("live", seventhslide::model::live_item_data(source));
    CHECK(live == seventhslide::model::live_item_data(source));
}

TEST_CASE("An audio file's fades go into its copy", "[signage][copy][audio]")
{
    const auto data = seventhslide::model::playback_item_data("ef56.mp3", "Prelude");
    const auto copy = copied("audio", data, {}, {{"fade_in_ms", 2000}, {"junk", true}});
    CHECK(copy.at("audio_fades") == json{{"fade_in_ms", 2000}});
    // A file that sets none adds none.
    CHECK_FALSE(copied("audio", data).contains("audio_fades"));
    // Only a sound's are its file's.
    CHECK_FALSE(copied("video", data, {}, {{"fade_in_ms", 2000}}).contains("audio_fades"));
}

TEST_CASE("A Freeform copy's decks go to the program's outputs of their shape", "[signage][copy][freeform]")
{
    auto doc = seventhslide::freeform::make_document("Notices", {"main", "foldback"});
    doc.decks[0].canvas = {1920, 1080};
    doc.decks[1].canvas = {1024, 768};
    doc.decks[1].slides.front().notes = "for the band";
    const json data{{"name", "Notices"}, {"document", doc.to_json()}};

    SECTION("by name and shape, else the first of its shape")
    {
        const auto lobby = program_output("Lobby", 3840, 2160);
        const auto foldback = program_output("Foldback", 800, 600);
        const auto copy = copied("freeform", data, {lobby, foldback});
        const auto read = seventhslide::freeform::load_document(copy.at("document"), "Notices");
        REQUIRE(read);
        REQUIRE(read->decks.size() == 2);
        const auto* to_lobby = seventhslide::freeform::find_deck(*read, lobby.id);
        const auto* to_foldback = seventhslide::freeform::find_deck(*read, foldback.id);
        REQUIRE(to_lobby != nullptr);
        REQUIRE(to_foldback != nullptr);
        // Fitted to each output's canvas.
        CHECK(to_lobby->canvas == seventhslide::geom::CanvasSize{3840, 2160});
        CHECK(to_foldback->slides.front().notes == "for the band");
        CHECK(copy.at("name") == "Notices");
    }
    SECTION("a deck with no output of its shape goes")
    {
        const auto copy = copied("freeform", data, {program_output("Wide", 1920, 1080)});
        const auto read = seventhslide::freeform::load_document(copy.at("document"), "Notices");
        REQUIRE(read);
        REQUIRE(read->decks.size() == 1);
        CHECK(read->decks.front().canvas == seventhslide::geom::CanvasSize{1920, 1080});
    }
    SECTION("none of its shape: no copy, and why")
    {
        const auto copy = copy_for_program("freeform", data, library_outputs(),
                                           {program_output("Square", 1080, 1080)});
        CHECK_FALSE(copy.data);
        CHECK(copy.refusal.find("shape") != std::string::npos);
    }
}

TEST_CASE("A divider is not an entry", "[signage][copy]")
{
    const auto copy = copy_for_program("divider", {{"title", "Word"}}, library_outputs(),
                                       {program_output("Lobby", 1920, 1080)});
    CHECK_FALSE(copy.data);
    CHECK_FALSE(copy.refusal.empty());
}
