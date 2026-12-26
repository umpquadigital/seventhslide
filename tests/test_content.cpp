#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/action.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/util/word_list.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using seventhslide::model::BiblePassage;
using seventhslide::model::PassageVerse;
using seventhslide::model::ServiceItem;
using seventhslide::model::Song;
using seventhslide::model::k_item_type_bible;
using seventhslide::model::k_item_type_song;
using seventhslide::model::k_item_type_video;

namespace {

[[nodiscard]] Song sample_song()
{
    return {.title = "Holy Holy",
            .lyrics = "---[Verse:1]---\nLine\n",
            .verse_order = "v1",
            .authors = {seventhslide::model::Author{"A", {{.type = "words"}}}, "B"},
            .songbooks = {{"SDA Hymnal", "1", "Nicaea"}, {"Baptist Hymnal", "2", {}}},
            .theme_map = {{"Main", {{"song", {{"theme", "tid"}}}}}},
            .copyright = "©",
            .ccli_song_number = "123",
            .show_copyright = true,
            .key = "G",
            .transpose = -3,
            .capo = 2,
            .play_spelling = seventhslide::music::Spelling::Flats,
            .meter = "11.12.12.10",
            .topics = {"Christmas", "Second Coming"},
            .comments = "Slow the last chorus."};
}

} // namespace

TEST_CASE("Song JSON holds the song's content, not its row id", "[model][content]")
{
    auto s = sample_song();
    s.id = 42;
    const auto j = s.to_json();
    REQUIRE_FALSE(j.contains("id"));
    REQUIRE(j.at("authors").at(0).at("name") == "A");

    auto again = Song::from_json(j);
    REQUIRE_FALSE(again.id.has_value());
    again.id = s.id;
    REQUIRE(again == s);
}

TEST_CASE("Song topics keep their spelling, without repeats", "[model][content]")
{
    auto j = sample_song().to_json();
    j["topics"] = nlohmann::json::array({"  Second   Coming ", "christmas", "", "Christmas", 7});
    REQUIRE(Song::from_json(j).topics == std::vector<std::string>{"Second Coming", "christmas"});

    auto many = nlohmann::json::array();
    for (int i = 0; i < 30; ++i) {
        many.push_back("Topic " + std::to_string(i));
    }
    j["topics"] = many;
    REQUIRE(Song::from_json(j).topics.size() == seventhslide::util::k_max_list_words);
}

TEST_CASE("A song keeps how it is played as a move, a capo and a spelling", "[model][content]")
{
    using seventhslide::music::Spelling;
    auto j = sample_song().to_json();
    CHECK(j.at("transpose") == -3);
    CHECK(j.at("capo") == 2);
    CHECK(j.at("play_spelling") == "flats");
    CHECK(Song{}.to_json().at("play_spelling") == "");

    // A move of an octave or more plays the same chords as what is left of
    // it, in its own direction; a capo is on a fret from 0 to 11.
    const auto read = [&](nlohmann::json transpose, nlohmann::json capo, nlohmann::json spelling) {
        j["transpose"] = std::move(transpose);
        j["capo"] = std::move(capo);
        j["play_spelling"] = std::move(spelling);
        return Song::from_json(j);
    };
    CHECK(read(14, 3, "sharps").transpose == 2);
    CHECK(read(14, 3, "sharps").play_spelling == Spelling::Sharps);
    CHECK(read(-13, 3, "flats").transpose == -1);
    CHECK(read(12, 3, "flats").transpose == 0);
    CHECK(read(11, 3, "flats").transpose == 11);
    CHECK(read(2.6, 3, "flats").transpose == 3);
    CHECK(read(2, -1, "flats").capo == 0);
    CHECK(read(2, 15, "flats").capo == 11);
    CHECK(read("two", "x", "Flats").transpose == 0);
    CHECK(read("two", "x", "Flats").capo == 0);
    CHECK(read("two", "x", "Flats").play_spelling == Spelling::Auto);
    CHECK(read(1, 1, 3).play_spelling == Spelling::Auto);
    // Not moved: there is no key moved into to name.
    CHECK(read(0, 3, "flats").play_spelling == Spelling::Auto);
    CHECK(read(12, 3, "sharps").play_spelling == Spelling::Auto);
}

TEST_CASE("A song row plays exactly the song it was copied from", "[model][content]")
{
    const auto song = sample_song();

    ServiceItem it{.item_id = 10, .item_type = std::string{k_item_type_song},
                   .data = song.to_json()};
    REQUIRE(it.song() == song);
    REQUIRE(it.title() == "Holy Holy");

    // What the row shows follows the stored data, with nothing to refresh.
    it.data["title"] = "Renamed";
    REQUIRE(it.title() == "Renamed");
    REQUIRE(it.song().title == "Renamed");
}

TEST_CASE("ServiceItem titles per kind", "[model][content]")
{
    const ServiceItem bible{.item_type = std::string{k_item_type_bible},
                            .data = {{"ref", "John 3:16"}, {"book", "John"},
                                     {"chapter", 3}, {"verse_start", 16}, {"verse_end", 16}}};
    REQUIRE(bible.title() == "John 3:16");

    const ServiceItem video{.item_type = std::string{k_item_type_video},
                            .data = {{"filename", "clip.mp4"}}};
    REQUIRE(video.title() == "clip.mp4");

    const ServiceItem divider{.item_type = std::string{seventhslide::model::k_item_type_divider}};
    REQUIRE(divider.title() == "Section");

    // A live source by the name it has when it plays: a stream without one of
    // its own by its address, without its password.
    const auto live = [](nlohmann::json data) {
        return ServiceItem{.item_type = std::string{seventhslide::model::k_item_type_live},
                           .data = std::move(data)}
            .title();
    };
    const std::string url = "rtsp://admin:hunter2@cam/1";
    const std::string shown = "rtsp://admin:\u2022\u2022\u2022@cam/1";
    CHECK(live({{"kind", "stream"}, {"name", "Lobby"}, {"url", url}}) == "Lobby");
    CHECK(live({{"kind", "stream"}, {"url", url}}) == shown);
    CHECK(live({{"kind", "stream"}, {"name", ""}, {"url", url}}) == shown);
    CHECK(live({{"kind", "stream"}, {"name", url}, {"url", url}}) == shown);
    // One this build cannot play has its stored name, or else its type's.
    CHECK(live({{"kind", "sdi"}, {"name", "Camera 3"}}) == "Camera 3");
    CHECK(live({{"kind", ""}, {"name", ""}}) == "Live source");
    CHECK(live(nlohmann::json::object()) == "Live source");

    // A song row with no title falls back to its type, never to nothing.
    const ServiceItem untitled{.item_type = std::string{k_item_type_song}};
    REQUIRE(untitled.title() == "song");
}

TEST_CASE("ServiceItem freeform title strips markup", "[model][content]")
{
    const auto freeform = [](nlohmann::json data) {
        return ServiceItem{.item_type = std::string{seventhslide::model::k_item_type_freeform},
                           .data = std::move(data)};
    };
    REQUIRE(freeform({{"name", "<b>Welcome</b>  "}}).title() == "Welcome");
    REQUIRE(freeform({{"name", "<b></b>"}}).title() == "Untitled");
    REQUIRE(freeform({{"name", ""}}).title() == "Untitled");
    REQUIRE(freeform(nlohmann::json::object()).title() == "Untitled");
    // Angle brackets that are not a tag are part of the name.
    REQUIRE(freeform({{"name", "Kids <3 VBS"}}).title() == "Kids <3 VBS");
    REQUIRE(freeform({{"name", "Cue card"}}).title() == "Cue card");
}

TEST_CASE("JSON that is not an object reads as each type's defaults", "[model][content]")
{
    using namespace seventhslide::model;
    const nlohmann::json inputs[] = {nullptr, nlohmann::json::array({1, "a"}), "text"};
    for (const auto& j : inputs) {
        CAPTURE(j.dump());
        CHECK(AppSettings::from_json(j).to_json() == AppSettings{}.to_json());
        CHECK(MachineSettings::from_json(j).to_json() == MachineSettings{}.to_json());
        CHECK(Song::from_json(j) == Song{});
        CHECK(BiblePassage::from_json(j).to_json() == BiblePassage{}.to_json());
        CHECK(j.get<StackDef>() == StackDef{});
        CHECK(StackTypeDefaults::from_json(j).to_json() == StackTypeDefaults{}.to_json());
        CHECK(nlohmann::json(j.get<ThemeEntry>()) == nlohmann::json(ThemeEntry{}));
        CHECK(OutputConfig::from_dict(j).to_persist_dict() == OutputConfig{}.to_persist_dict());
    }
}

TEST_CASE("BiblePassage JSON round-trips its verses", "[model][content]")
{
    BiblePassage p{.book = "Romans", .chapter = 8, .verse_start = 28, .verse_end = 29,
                   .ref = "Romans 8:28-29", .version = "ESV",
                   .verses = {{28, "And we know"}, {29, "For whom"}}};
    const auto j = p.to_json();
    REQUIRE(j.at("verses").at(1) == nlohmann::json{{"verse_num", 29}, {"text", "For whom"}});

    const auto again = BiblePassage::from_json(j);
    REQUIRE(again.ref == "Romans 8:28-29");
    REQUIRE(again.version == "ESV");
    REQUIRE(again.verses == p.verses);
}

// Stored passages are read tolerantly: a wrong type reads as absent instead of
// throwing out of whatever loaded it.
TEST_CASE("BiblePassage reads malformed verse rows without throwing", "[model][json]")
{
    const nlohmann::json j = {
        {"chapter", "three"},
        {"verses", {{{"verse_num", "16"}, {"text", 5}}, "loose", {{"verse_num", 17}}}},
    };
    BiblePassage p;
    REQUIRE_NOTHROW(p = BiblePassage::from_json(j));
    REQUIRE(p.chapter == 0);
    REQUIRE(p.verses == std::vector<PassageVerse>{{0, ""}, {0, ""}, {17, ""}});
}

TEST_CASE("A row's actions read back as they were set", "[model][actions]")
{
    using seventhslide::model::Action;
    using seventhslide::model::actions_of;
    using seventhslide::model::ClearAction;
    using seventhslide::model::PlayAction;

    ServiceItem item{.item_type = "song", .data = {{"title", "Hymn"}}};
    CHECK(actions_of(item).empty());
    const std::vector<Action> actions{PlayAction{12}, ClearAction{"main"}, PlayAction{15}};
    seventhslide::model::set_actions(item, actions);
    CHECK(actions_of(item) == actions);
    CHECK(item.title() == "Hymn");

    // 12 is 21 now, and 15 is gone.
    const auto row_for = [](std::int64_t id) {
        return id == 12 ? std::optional<std::int64_t>(21) : std::nullopt;
    };
    CHECK(seventhslide::model::repoint_plays(item, row_for));
    CHECK(actions_of(item) == std::vector<Action>{PlayAction{21}, ClearAction{"main"}});
    CHECK_FALSE(seventhslide::model::repoint_plays(item, [](std::int64_t id) { return std::optional(id); }));

    seventhslide::model::set_actions(item, {});
    CHECK_FALSE(item.data.contains("actions"));

    // What is no action is passed over.
    item.data["actions"] = nlohmann::json::parse(R"([7, {}, {"play": "x"}, {"clear": ""}, {"clear": "main"}])");
    CHECK(actions_of(item) == std::vector<Action>{ClearAction{"main"}});
    item.data["actions"] = 7;
    CHECK(actions_of(item).empty());
}

TEST_CASE("ContentKind is the one content vocabulary", "[model][content]")
{
    using seventhslide::model::ContentKind;
    using seventhslide::model::content_kind_from_string;
    using seventhslide::model::to_string;
    using seventhslide::scene::SceneMode;
    using seventhslide::scene::scene_mode_for;

    for (const auto kind : {ContentKind::Song, ContentKind::Bible, ContentKind::Freeform,
                            ContentKind::Image, ContentKind::Video,
                            ContentKind::Divider}) {
        REQUIRE(content_kind_from_string(to_string(kind)) == kind);
    }
    REQUIRE(to_string(ContentKind::Empty).empty());
    REQUIRE(content_kind_from_string("nope") == ContentKind::Empty);
    // A folder of images is not one thing: a service holds its images.
    REQUIRE(content_kind_from_string("image_folder") == ContentKind::Empty);

    REQUIRE(scene_mode_for(ContentKind::Image) == SceneMode::Image);
    REQUIRE(scene_mode_for(ContentKind::Divider) == SceneMode::Empty);
    REQUIRE(scene_mode_for(ContentKind::Video) == SceneMode::Video);

    ServiceItem item;
    item.item_type = "image";
    REQUIRE(item.kind() == ContentKind::Image);
}

