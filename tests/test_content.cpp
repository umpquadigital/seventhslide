#include <catch2/catch_test_macros.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using seventhslide::model::Author;
using seventhslide::model::BiblePassage;
using seventhslide::model::PassageVerse;
using seventhslide::model::ServiceItem;
using seventhslide::model::Song;
using seventhslide::model::StyleProfile;
using seventhslide::model::k_item_type_bible;
using seventhslide::model::k_item_type_song;
using seventhslide::model::k_item_type_video;

namespace {

[[nodiscard]] Song sample_song()
{
    Song s;
    s.title = "Holy Holy";
    s.lyrics = "---[Verse:1]---\nLine\n";
    s.verse_order = "v1";
    s.authors = {"A", "B"};
    s.songbooks = {{"SDA Hymnal", "1", "Nicaea"}, {"Baptist Hymnal", "2", {}}};
    s.theme_map = {{"Main", {{"song", {{"theme", "tid"}}}}}};
    s.copyright = "©";
    s.ccli_song_number = "123";
    s.show_copyright = true;
    s.key = "G";
    s.transpose = -3;
    s.capo = 2;
    s.play_spelling = seventhslide::music::Spelling::Flats;
    s.meter = "11.12.12.10";
    s.topics = {"Christmas", "Second Coming"};
    s.comments = "Slow the last chorus.";
    return s;
}

} // namespace

TEST_CASE("Song JSON holds the song's content, not its row id", "[model][content]")
{
    auto s = sample_song();
    s.id = 42;
    const auto j = s.to_json();
    REQUIRE_FALSE(j.contains("id"));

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

    std::vector<std::string> many;
    for (int i = 0; i < 30; ++i) {
        many.push_back("Topic " + std::to_string(i));
    }
    REQUIRE(seventhslide::model::normalize_song_topics(many).size()
            == seventhslide::model::k_max_song_topics);

    // A song stored before topics existed reads as having none.
    j.erase("topics");
    j.erase("comments");
    const auto old = Song::from_json(j);
    REQUIRE(old.topics.empty());
    REQUIRE(old.comments.empty());
}

TEST_CASE("A song keeps how it is played as a move, a capo and a spelling", "[model][content]")
{
    using seventhslide::music::Spelling;
    auto j = sample_song().to_json();
    CHECK(j.at("transpose") == -3);
    CHECK(j.at("capo") == 2);
    CHECK(j.at("play_spelling") == "flats");

    // Played as written, with no capo, before the fields existed.
    j.erase("transpose");
    j.erase("capo");
    j.erase("play_spelling");
    const auto old = Song::from_json(j);
    CHECK(old.transpose == 0);
    CHECK(old.capo == 0);
    CHECK(old.play_spelling == Spelling::Auto);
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

TEST_CASE("Song authors read name and role objects", "[model][content]")
{
    const nlohmann::json j{
        {"title", "T"},
        {"authors", nlohmann::json::array({
            {{"name", "Ada"}, {"roles", {{{"type", "words"}}}}},
            {{"name", "Charles"}, {"roles", {{{"type", "music"}}}}},
        })},
    };
    const auto s = Song::from_json(j);
    REQUIRE(s.authors.size() == 2);
    REQUIRE(s.authors[0].name == "Ada");
    REQUIRE(s.authors[0].roles.at(0).type == seventhslide::model::k_author_role_words);
    REQUIRE(s.authors[1].name == "Charles");
    REQUIRE(s.authors[1].roles.at(0).type == seventhslide::model::k_author_role_music);
    REQUIRE(Song::from_json(s.to_json()).authors == s.authors);
}

TEST_CASE("A song row plays exactly the song it was copied from", "[model][content]")
{
    const auto song = sample_song();

    ServiceItem it;
    it.item_id = 10;
    it.item_type = std::string{k_item_type_song};
    it.data = song.to_json();
    REQUIRE(it.song() == song);
    REQUIRE(it.title() == "Holy Holy");

    // What the row shows follows the stored data, with nothing to refresh.
    it.data["title"] = "Renamed";
    REQUIRE(it.title() == "Renamed");
    REQUIRE(it.song().title == "Renamed");
}

TEST_CASE("Two service items are equal only when every field is", "[model][content]")
{
    ServiceItem item;
    item.item_id = 10;
    item.order_num = 2;
    item.data = {{"title", "Hymn"}};
    REQUIRE(item == ServiceItem(item));
    for (const auto& change : std::vector<void (*)(ServiceItem&)>{
             [](ServiceItem& other) { other.item_id = 11; },
             [](ServiceItem& other) { other.order_num = 3; },
             [](ServiceItem& other) { other.item_type = "bible"; },
             [](ServiceItem& other) { other.data["title"] = "Psalm"; }}) {
        ServiceItem other = item;
        change(other);
        CHECK(other != item);
    }
}

TEST_CASE("ServiceItem titles per kind", "[model][content]")
{
    ServiceItem bible;
    bible.item_type = std::string{k_item_type_bible};
    bible.data = {{"ref", "John 3:16"}, {"book", "John"},
                  {"chapter", 3}, {"verse_start", 16}, {"verse_end", 16}};
    REQUIRE(bible.title() == "John 3:16");

    ServiceItem video;
    video.item_type = std::string{k_item_type_video};
    video.data = {{"filename", "clip.mp4"}};
    REQUIRE(video.title() == "clip.mp4");

    ServiceItem divider;
    divider.item_type = std::string{seventhslide::model::k_item_type_divider};
    REQUIRE(divider.title() == "Section");

    // A song row with no title falls back to its type, never to nothing.
    ServiceItem untitled;
    untitled.item_type = std::string{k_item_type_song};
    REQUIRE(untitled.title() == "song");
}

TEST_CASE("ServiceItem freeform title strips markup", "[model][content]")
{
    const auto freeform = [](nlohmann::json data) {
        ServiceItem item;
        item.item_type = std::string{seventhslide::model::k_item_type_freeform};
        item.data = std::move(data);
        return item;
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
        CHECK(StackDef::from_json(j) == StackDef{});
        CHECK(StackTypeDefaults::from_json(j).to_json() == StackTypeDefaults{}.to_json());
        CHECK(nlohmann::json(j.get<ThemeEntry>()) == nlohmann::json(ThemeEntry{}));
        CHECK(OutputConfig::from_dict(j).to_persist_dict() == OutputConfig{}.to_persist_dict());
    }
}

TEST_CASE("BiblePassage JSON round-trips its verses", "[model][content]")
{
    BiblePassage p;
    p.book = "Romans";
    p.chapter = 8;
    p.verse_start = 28;
    p.verse_end = 29;
    p.ref = "Romans 8:28-29";
    p.version = "ESV";
    p.verses = {{28, "And we know"}, {29, "For whom"}};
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

TEST_CASE("StyleProfile starts with outputs and songs", "[model][content]")
{
    const auto data = StyleProfile::empty_data();
    REQUIRE(data.at("outputs").empty());
    REQUIRE(data.at("songs").empty());
    REQUIRE_FALSE(data.contains("ann_items"));
}

TEST_CASE("service item also_play helpers round-trip ids", "[model][content]")
{
    using seventhslide::model::service_item_also_play;
    using seventhslide::model::set_service_item_also_play;

    ServiceItem item;
    item.item_type = "song";
    item.data = {{"title", "Hymn"}};
    REQUIRE(service_item_also_play(item).empty());
    REQUIRE(item.title() == "Hymn");

    set_service_item_also_play(item, {12, 12, -1, 15});
    REQUIRE(service_item_also_play(item) == std::vector<std::int64_t>{12, 15});

    set_service_item_also_play(item, {});
    REQUIRE(service_item_also_play(item).empty());
    REQUIRE_FALSE(item.data.contains("also_play"));

    // Only a list names companions.
    item.data["also_play"] = 7;
    REQUIRE(service_item_also_play(item).empty());
}

TEST_CASE("ContentKind is the one content vocabulary", "[model][content]")
{
    using seventhslide::model::ContentKind;
    using seventhslide::model::content_kind_from_string;
    using seventhslide::model::to_string;
    using seventhslide::scene::SceneMode;
    using seventhslide::scene::scene_mode_for;
    using seventhslide::build::BuildKind;
    using seventhslide::build::build_kind_for;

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
    REQUIRE(build_kind_for(ContentKind::Freeform) == BuildKind::Freeform);
    REQUIRE(build_kind_for(ContentKind::Image) == BuildKind::Empty);
    REQUIRE(build_kind_for(ContentKind::Video) == BuildKind::Empty);

    ServiceItem item;
    item.item_type = "image";
    REQUIRE(item.kind() == ContentKind::Image);
}

