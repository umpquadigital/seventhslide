#include <catch2/catch_test_macros.hpp>

#include <seventhslide/media/audio_levels.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <variant>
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
    const auto past = read(14, 15, "sharps");
    CHECK(past.transpose == 2);
    CHECK(past.capo == 11);
    CHECK(past.play_spelling == Spelling::Sharps);
    CHECK(read(2.6, 3, "flats").transpose == 3);
    const auto odd = read("two", "x", "Flats");
    CHECK(odd.transpose == 0);
    CHECK(odd.capo == 0);
    CHECK(odd.play_spelling == Spelling::Auto);
    CHECK(read(1, 1, 3).play_spelling == Spelling::Auto);
    // Not moved: there is no key moved into to name.
    CHECK(read(12, 3, "sharps").play_spelling == Spelling::Auto);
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
                   .theme_map = {{"Main", {{"bible", {{"theme", "tid"}}}}}},
                   .verses = {{28, "And we know"}, {29, "For whom"}}};
    const auto j = p.to_json();
    REQUIRE(j == nlohmann::json{{"book", "Romans"}, {"chapter", 8}, {"verse_start", 28}, {"verse_end", 29},
                                {"ref", "Romans 8:28-29"}, {"version", "ESV"},
                                {"theme_map", {{"Main", {{"bible", {{"theme", "tid"}}}}}}},
                                {"verses", {{{"verse_num", 28}, {"text", "And we know"}},
                                            {{"verse_num", 29}, {"text", "For whom"}}}}});
    REQUIRE(BiblePassage::from_json(j).to_json() == j);
}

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
    using seventhslide::model::TimerAction;
    using seventhslide::model::TimerWork;

    ServiceItem item{.item_type = "song", .data = {{"title", "Hymn"}}};
    CHECK(actions_of(item).empty());
    const std::vector<Action> actions{PlayAction{12}, ClearAction{"main"}, PlayAction{15},
                                      TimerAction{TimerWork::Start, "a"}, TimerAction{TimerWork::Pause, "b"}, TimerAction{TimerWork::Reset, "a"}};
    seventhslide::model::set_actions(item, actions);
    CHECK(actions_of(item) == actions);
    CHECK(item.title() == "Hymn");

    CHECK(item.data["actions"][3] == nlohmann::json{{"start_timer", "a"}});

    // 12 is 21 now, and 15 is gone.
    CHECK(seventhslide::model::edit_actions(item, [](Action& action) {
        auto* play = std::get_if<PlayAction>(&action);
        if (play == nullptr) {
            return true;
        }
        const bool kept = play->item_id == 12;
        play->item_id = 21;
        return kept;
    }));
    CHECK(actions_of(item)
          == std::vector<Action>{PlayAction{21}, ClearAction{"main"}, TimerAction{TimerWork::Start, "a"},
                                 TimerAction{TimerWork::Pause, "b"}, TimerAction{TimerWork::Reset, "a"}});
    CHECK_FALSE(seventhslide::model::edit_actions(item, [](Action&) { return true; }));

    seventhslide::model::set_actions(item, {});
    CHECK_FALSE(item.data.contains("actions"));

    // What is no action is passed over.
    item.data["actions"] = nlohmann::json::parse(
        R"([7, {}, {"play": "x"}, {"clear": ""}, {"start_timer": ""}, {"stop_timer": "a"}, {"clear": "main"}])");
    CHECK(actions_of(item) == std::vector<Action>{ClearAction{"main"}});
    // One that names what it cannot read is never one for every output.
    item.data["actions"] = nlohmann::json::parse(
        R"([{"blank": 1}, {"blank": true, "output": ""}, {"blank": true, "stack": 7},
            {"freeze": true, "output": "a", "stack": "b"}, {"freeze": true, "group": "c"}, {"message": 7},
            {"message": "Please\nstand"}, {"message": " "}])");
    CHECK(actions_of(item).empty());
    item.data["actions"] = 7;
    CHECK(actions_of(item).empty());
}

TEST_CASE("Media actions read back as they were set, a time that cannot be passed over", "[model][actions]")
{
    using seventhslide::model::MediaAction;
    using seventhslide::model::MediaWork;
    constexpr int longest = seventhslide::model::k_longest_seek_s;
    std::vector<seventhslide::model::Action> actions{
        MediaAction{MediaWork::Play, "main"},         MediaAction{MediaWork::Pause, "main"},
        MediaAction{MediaWork::Restart, "music"},     MediaAction{MediaWork::Seek, "main", 0},
        MediaAction{MediaWork::Seek, "main", longest}, MediaAction{MediaWork::Skip, "main", 10},
        MediaAction{MediaWork::Skip, "main", -longest}};
    actions.back().header_only = true;
    ServiceItem item{.item_type = "song"};
    seventhslide::model::set_actions(item, actions);
    CHECK(seventhslide::model::actions_of(item) == actions);
    CHECK(item.data["actions"][1] == nlohmann::json{{"pause_media", "main"}});
    CHECK(item.data["actions"][3] == nlohmann::json{{"seek_media", "main"}, {"seconds", 0}});

    item.data["actions"] = nlohmann::json::parse(
        R"([{"seek_media": "main"}, {"seek_media": "main", "seconds": -1}, {"seek_media": "main", "seconds": "9"},
            {"seek_media": "main", "seconds": 360000}, {"skip_media": "main", "seconds": 0},
            {"skip_media": "main", "seconds": -360000}, {"skip_media": "main", "seconds": 1e12},
            {"play_media": "main", "seconds": 3}, {"play_media": ""}, {"play_media": 7}])");
    CHECK(seventhslide::model::actions_of(item).empty());
}

TEST_CASE("Mixer actions read back from their text as they were set, silence too", "[model][actions]")
{
    using seventhslide::model::MixerAction;
    using Of = MixerAction::Of;
    using Work = MixerAction::Work;
    std::vector<seventhslide::model::Action> actions{
        MixerAction{Work::Level, Of::Stack, "main", -12.5}, MixerAction{Work::Level, Of::Output, "out", 0.0},
        MixerAction{Work::Level, Of::Stack, "main", seventhslide::media::k_fader_floor_db},
        MixerAction{Work::Mute, Of::Output, "out"}, MixerAction{Work::Unmute, Of::Stack, "main"}};
    actions.back().header_only = true;
    ServiceItem item{.item_type = "song"};
    seventhslide::model::set_actions(item, actions);
    item.data = nlohmann::json::parse(item.data.dump());
    CHECK(seventhslide::model::actions_of(item) == actions);
    CHECK(item.data["actions"][0] == nlohmann::json{{"level", -12.5}, {"stack", "main"}});
    CHECK(item.data["actions"][3] == nlohmann::json{{"mute", true}, {"output", "out"}});

    item.data["actions"] = nlohmann::json::parse(
        R"([{"level": -6}, {"level": null, "stack": "a"}, {"level": "-6", "stack": "a"}, {"level": 0.1, "stack": "a"},
            {"level": -96.1, "stack": "a"}, {"level": -6, "stack": ""}, {"level": -6, "stack": 7},
            {"level": -6, "stack": "a", "output": "b"}, {"level": -6, "mute": true, "stack": "a"},
            {"mute": true}, {"mute": 1, "stack": "a"}, {"mute": true, "level": -6},
            {"level": -6, "stack": "a"}])");
    CHECK(seventhslide::model::actions_of(item)
          == std::vector<seventhslide::model::Action>{MixerAction{Work::Level, Of::Stack, "a", -6.0}});
    CHECK_FALSE(seventhslide::model::level_fits(std::numeric_limits<double>::quiet_NaN()));
}

TEST_CASE("Output actions read back as they were set, one that names too little passed over", "[model][actions]")
{
    using seventhslide::model::OutputAction;
    using seventhslide::model::OutputWork;
    std::vector<seventhslide::model::Action> actions{
        OutputAction{OutputWork::ShowStack, "main", "out"}, OutputAction{OutputWork::HideStack, "main", "out"},
        OutputAction{OutputWork::ShowContent, "video", "out"}, OutputAction{OutputWork::HideContent, "song", "out"}};
    actions.back().header_only = true;
    ServiceItem item{.item_type = "song"};
    seventhslide::model::set_actions(item, actions);
    CHECK(seventhslide::model::actions_of(item) == actions);
    CHECK(item.data["actions"][0] == nlohmann::json{{"show_stack", "main"}, {"output", "out"}});
    CHECK(item.data["actions"][2] == nlohmann::json{{"show_content", "video"}, {"output", "out"}});

    item.data["actions"] = nlohmann::json::parse(
        R"([{"show_stack": "main"}, {"show_stack": "main", "output": ""}, {"show_stack": "", "output": "out"},
            {"hide_stack": 7, "output": "out"}, {"show_content": "divider", "output": "out"},
            {"hide_content": "smell", "output": "out"}])");
    CHECK(seventhslide::model::actions_of(item).empty());
}

TEST_CASE("Blank, freeze and message actions read back as they were set", "[model][actions]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    using seventhslide::model::MessageAction;
    using Of = DisplayAction::Of;
    // As long as one can be typed, whatever its letters take in bytes.
    std::string longest;
    for (int i = 0; i < seventhslide::model::k_longest_message; ++i) {
        longest += "\u0436";
    }
    const std::vector<seventhslide::model::Action> actions{
        DisplayAction{},
        DisplayAction{.what = Display::Blank, .on = false, .of = Of::Output, .id = "out"},
        DisplayAction{.what = Display::Freeze, .on = true, .of = Of::Stack, .id = "main"},
        DisplayAction{.what = Display::Freeze, .on = false},
        MessageAction{"Please stand"},
        MessageAction{},
        MessageAction{longest}};
    ServiceItem item{.item_type = "song"};
    seventhslide::model::set_actions(item, actions);
    CHECK(seventhslide::model::actions_of(item) == actions);
    CHECK(item.data["actions"][0] == nlohmann::json{{"blank", true}});
    CHECK(item.data["actions"][1] == nlohmann::json{{"blank", false}, {"output", "out"}});

    // For a section's header alone, each kind is as it was.
    auto header = actions;
    header.emplace_back(seventhslide::model::PlayAction{4});
    header.emplace_back(seventhslide::model::ClearAction{"main"});
    header.emplace_back(seventhslide::model::TimerAction{.timer_uid = "abc"});
    for (auto& action : header) {
        action.header_only = true;
    }
    seventhslide::model::set_actions(item, header);
    CHECK(seventhslide::model::actions_of(item) == header);
    CHECK(seventhslide::model::actions_of(item) != actions);
    CHECK(item.data["actions"][0] == nlohmann::json{{"blank", true}, {"header_only", true}});

    seventhslide::model::set_actions(item, {MessageAction{longest + "!"}});
    CHECK(seventhslide::model::actions_of(item).empty());
}

TEST_CASE("An unknown kind is none, and a divider paints nothing", "[model][content]")
{
    using seventhslide::model::ContentKind;
    using seventhslide::model::content_kind_from_string;
    using seventhslide::scene::SceneMode;
    using seventhslide::scene::scene_mode_for;

    REQUIRE(content_kind_from_string("nope") == ContentKind::Empty);
    // A folder of images is not one thing: a service holds its images.
    REQUIRE(content_kind_from_string("image_folder") == ContentKind::Empty);
    REQUIRE(scene_mode_for(ContentKind::Divider) == SceneMode::Empty);
}

