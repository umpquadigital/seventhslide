#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/theme_keys.hpp>

#include <algorithm>
#include <iterator>
#include <span>
#include <string_view>
#include <string>
#include <vector>

using seventhslide::model::OutputConfig;
using seventhslide::model::ThemeEntry;
using seventhslide::model::k_default_theme_priority;
using seventhslide::model::normalize_theme_priority;

TEST_CASE("theme key partitions match expected sizes", "[model][theme_keys]")
{
    using seventhslide::model::key_in;
    using seventhslide::model::k_bg_theme_keys;
    using seventhslide::model::k_bible_theme_keys;
    using seventhslide::model::k_media_theme_keys;
    using seventhslide::model::k_song_theme_keys;
    REQUIRE(std::size(k_song_theme_keys) == 12);
    REQUIRE(std::size(k_bible_theme_keys) == 4);
    REQUIRE(std::size(k_media_theme_keys) == 3);
    // What a live source shows once its signal is lost is the media theme's.
    REQUIRE(key_in("live_signal_loss", k_media_theme_keys));
    REQUIRE_FALSE(key_in("live_signal_loss", k_song_theme_keys));
    REQUIRE(std::size(seventhslide::model::k_bg_theme_keys) == 8);
    // A text theme's design is its element lists; the keys it still owns are
    // the packing policy the layout engine reads before any frame, each kind
    // its own.
    for (const auto keys : {std::span<const std::string_view>(k_song_theme_keys),
                            std::span<const std::string_view>(k_bible_theme_keys),
                            std::span<const std::string_view>(k_media_theme_keys)}) {
        // Each content type's transition, under its context's name.
        REQUIRE(key_in("elements", keys));
        REQUIRE(key_in("transitions", keys));
        REQUIRE_FALSE(key_in("show_lyrics", keys));
        REQUIRE_FALSE(key_in("video_enabled", keys));
        REQUIRE_FALSE(key_in("line_height", keys));
        REQUIRE_FALSE(key_in("background_type", keys));
        REQUIRE_FALSE(key_in("name", keys));
    }
    REQUIRE(key_in("follow_lines", k_song_theme_keys));
    REQUIRE(key_in("fluid_slides", k_song_theme_keys));
    REQUIRE(key_in("verse_gap", k_song_theme_keys));
    REQUIRE(key_in("show_title_slides", k_song_theme_keys));
    REQUIRE(key_in("bible_fluid_verses", k_bible_theme_keys));
    REQUIRE_FALSE(key_in("bible_fluid_verses", k_song_theme_keys));
    REQUIRE_FALSE(key_in("audio", k_media_theme_keys));
    REQUIRE_FALSE(key_in("audio", k_song_theme_keys));
    REQUIRE(key_in("background_type", k_bg_theme_keys));
    REQUIRE_FALSE(key_in("elements", k_bg_theme_keys));
    REQUIRE_FALSE(key_in("font_family", k_bg_theme_keys));
}

TEST_CASE("normalize_theme_priority accepts permutations and rejects junk", "[model][theme_keys]")
{
    const std::vector<std::string> custom{"global", "content", "service"};
    REQUIRE(normalize_theme_priority(custom) == custom);

    const auto fallback = normalize_theme_priority({"nope"});
    REQUIRE(fallback.size() == std::size(seventhslide::model::k_default_theme_priority));
    REQUIRE(fallback[0] == std::string{k_default_theme_priority[0]});
}

// Stored outputs still carry an ``index`` (their order is the row order) and
// may carry style keys from before themes owned them.
TEST_CASE("from_dict ignores the stored index and retired style keys", "[model][output]")
{
    nlohmann::json raw = {
        {"name", "Foldback"},
        {"font_size", 40},
        {"index", 7},
        {"canvas_width", 1920},
    };
    auto oc = OutputConfig::from_dict(raw);
    REQUIRE(oc.name == "Foldback");
    REQUIRE(oc.canvas_width == 1920);
    REQUIRE(oc.song_themes.empty());
    REQUIRE_FALSE(oc.to_persist_dict().contains("index"));
}

TEST_CASE("an ill-typed value costs that value, not the whole output", "[model][output_config]")
{
    const nlohmann::json stored = {
        {"id", 42},                      // wrong type
        {"name", "Stage"},
        {"canvas_width", "wide"},        // wrong type
        {"canvas_height", 720},
        {"category_defaults", {1, 2}},   // wrong type
        {"song_themes", {{{"id", 5}, {"name", "T"}, {"tags", {"ok", 3}}}, "junk"}},
        {"bg_themes", "not a list"},     // wrong type
        {"index", "first"},              // wrong type
    };

    OutputConfig oc;
    REQUIRE_NOTHROW(oc = OutputConfig::from_dict(stored));
    const OutputConfig defaults;

    REQUIRE(oc.name == "Stage");
    REQUIRE(oc.canvas_height == 720);
    REQUIRE(oc.id.empty());
    REQUIRE(oc.canvas_width == defaults.canvas_width);
    REQUIRE(oc.category_defaults == nlohmann::json::object());
    REQUIRE(oc.bg_themes.empty());
    REQUIRE(oc.song_themes.size() == 1);
    REQUIRE(oc.song_themes[0].id.empty());
    REQUIRE(oc.song_themes[0].name == "T");
    REQUIRE(oc.song_themes[0].tags == std::vector<std::string>{"ok"});
}

TEST_CASE("an output's stored form is every field, each under its own key", "[model][output]")
{
    // Sorted, as nlohmann::json keeps an object's keys.
    const std::string every_field =
        R"({"audio_fades":{"fade_in_ms":300,"fade_out_ms":900,"on_play_pause":true,"overlap_ms":400},)"
        R"("bg_themes":[{"id":"g1","name":"Dark","style":{"background_color":"#112233"}}],)"
        R"("bible_themes":[{"id":"b1","name":"Bible","style":{}}],"blank_backgrounds":true,)"
        R"("canvas_height":720,"canvas_width":1280,)"
        R"("category_defaults":{"song":{"bg":"g1","theme":"s1"}},)"
        R"("disabled_content_types":["video"],"enabled_stack_ids":["main","side"],)"
        R"("exempt_from_global_blank":true,"exempt_from_global_freeze":true,"icon":"tv",)"
        R"("id":"out-1","media_themes":[{"id":"m1","name":"Media","style":{}}],"name":"Main",)"
        R"("song_themes":[{"created_at":"2026-01-02T03:04:05","id":"s1","name":"Song",)"
        R"("style":{"follow_lines":2},"tags":["a","b"]}]})";
    const auto read = OutputConfig::from_dict(nlohmann::json::parse(every_field));
    CHECK(read.to_persist_dict().dump() == every_field);
    CHECK(read.name == "Main");
    CHECK(read.canvas_width == 1280);
    REQUIRE(read.song_themes.size() == 1);
    CHECK(read.song_themes[0].id == "s1");
    CHECK(read.song_themes[0].created_at == "2026-01-02T03:04:05");
    REQUIRE(read.bible_themes.size() == 1);
    CHECK(read.bible_themes[0].id == "b1");
    REQUIRE(read.media_themes.size() == 1);
    CHECK(read.media_themes[0].id == "m1");
    REQUIRE(read.bg_themes.size() == 1);
    CHECK(read.bg_themes[0].id == "g1");
    CHECK(read.disabled_content_types == std::vector<std::string>{"video"});
    CHECK(read.category_defaults["song"]["theme"] == "s1");
    CHECK(read.audio_fades == seventhslide::model::AudioFades{300, 900, 400, true});

    const std::string fresh =
        R"({"audio_fades":{"fade_in_ms":0,"fade_out_ms":0,"on_play_pause":false,"overlap_ms":0},)"
        R"("bg_themes":[],"bible_themes":[],"blank_backgrounds":false,)"
        R"("canvas_height":1080,"canvas_width":1920,)"
        R"("category_defaults":{},"disabled_content_types":[],"enabled_stack_ids":[],)"
        R"("exempt_from_global_blank":false,"exempt_from_global_freeze":false,)"
        R"("icon":"display","id":"","media_themes":[],"name":"","song_themes":[]})";
    CHECK(OutputConfig{}.to_persist_dict().dump() == fresh);
    CHECK(OutputConfig::from_dict(nlohmann::json::object()).to_persist_dict().dump() == fresh);
}

TEST_CASE("a theme entry keeps its fields and no others", "[model][output]")
{
    const auto stored = nlohmann::json::parse(
        R"({"created_at":"2026-01-02T03:04:05","id":"s1","name":"Song",)"
        R"("style":{"follow_lines":2},"tags":["a"],"title_layout_id":"layout-1"})");
    const auto entry = stored.get<ThemeEntry>();
    CHECK(entry.id == "s1");
    CHECK(entry.name == "Song");
    CHECK(entry.style == nlohmann::json{{"follow_lines", 2}});
    CHECK(entry.tags == std::vector<std::string>{"a"});
    CHECK(entry.created_at == "2026-01-02T03:04:05");
    auto kept = stored;
    kept.erase("title_layout_id");
    CHECK(nlohmann::json(entry) == kept);

    // A created_at that is not a string, or none, is not written.
    const auto odd = nlohmann::json{{"id", "b1"}, {"created_at", 7}}.get<ThemeEntry>();
    CHECK(odd.created_at.empty());
    CHECK_FALSE(nlohmann::json(odd).contains("created_at"));
}

TEST_CASE("audio fades are read each in range", "[model][output][audio]")
{
    using seventhslide::model::AudioFades;
    // Out of range or not a number: clamped, or a cut.
    const auto read = AudioFades::from_json(
        {{"fade_in_ms", -5}, {"fade_out_ms", 999999}, {"overlap_ms", "long"}});
    CHECK(read == AudioFades{0, seventhslide::model::k_audio_fade_max_ms, 0});
    CHECK(AudioFades::from_json(nullptr) == AudioFades{});
}

TEST_CASE("an audio file's fades hold over a service's, and both over an output's",
          "[model][audio]")
{
    using seventhslide::model::AudioFades;
    using seventhslide::model::resolve_audio_fades;
    using seventhslide::model::set_audio_fades;
    const AudioFades output{300, 900, 400};
    const auto none = nlohmann::json::object();
    // Neither sets any: the output's.
    CHECK(resolve_audio_fades(output, none, none) == output);
    CHECK(resolve_audio_fades(output, nullptr, nullptr) == output);
    // The service's over the output's, field by field.
    const nlohmann::json service = {{"fade_out_ms", 2000}, {"overlap_ms", 0}};
    CHECK(resolve_audio_fades(output, service, none) == AudioFades{300, 2000, 0});
    // The file's over both.
    const nlohmann::json file = {{"fade_out_ms", 5000}};
    CHECK(resolve_audio_fades(output, service, file) == AudioFades{300, 5000, 0});
    CHECK(resolve_audio_fades(output, none, file) == AudioFades{300, 5000, 400});

    // Only the three are kept, each a number, clamped; nothing else is set.
    const nlohmann::json typed = {
        {"fade_in_ms", 0}, {"fade_out_ms", 70000}, {"overlap_ms", "x"}, {"loud", 3}};
    CHECK(set_audio_fades(typed)
          == nlohmann::json{{"fade_in_ms", 0},
                            {"fade_out_ms", seventhslide::model::k_audio_fade_max_ms}});
    CHECK(set_audio_fades("slow").empty());
    CHECK(resolve_audio_fades(output, typed, none)
          == AudioFades{0, seventhslide::model::k_audio_fade_max_ms, 400});
}

TEST_CASE("a service's audio fades are each output's", "[model][audio]")
{
    using seventhslide::model::rekey_service_audio_fades;
    using seventhslide::model::service_audio_fades_on;
    using seventhslide::model::set_service_audio_fades;
    using nlohmann::json;

    // Kept by output: only the fields each sets, an output setting none left
    // out, and nothing that is not an output's.
    const json typed = {{"main", {{"fade_in_ms", 500}, {"loud", 3}}},
                        {"stage", {{"fade_out_ms", "x"}}},
                        {"", {{"fade_in_ms", 100}}},
                        {"fade_out_ms", 2000}};
    const json per_output = set_service_audio_fades(typed);
    CHECK(per_output == json{{"main", {{"fade_in_ms", 500}}}});
    CHECK(set_service_audio_fades("slow").empty());
    // Each output hears its own, another output none.
    CHECK(service_audio_fades_on(per_output, "main") == json{{"fade_in_ms", 500}});
    CHECK(service_audio_fades_on(per_output, "stage").empty());
    CHECK(service_audio_fades_on(per_output, "").empty());
    CHECK(service_audio_fades_on("slow", "main").empty());

    // Each output's fades resolve over its own output's.
    using seventhslide::model::AudioFades;
    using seventhslide::model::resolve_audio_fades;
    const AudioFades output{300, 900, 400};
    CHECK(resolve_audio_fades(output, service_audio_fades_on(per_output, "main"), json::object())
          == AudioFades{500, 900, 400});
    CHECK(resolve_audio_fades(output, service_audio_fades_on(per_output, "stage"), json::object())
          == output);

    // Onto other outputs (a package's onto the library's): each under the id
    // its output's maps to; one not mapped, or mapped to none, left out.
    const json file = {{"a", {{"fade_in_ms", 500}}},
                       {"b", {{"overlap_ms", 200}}},
                       {"c", {{"fade_out_ms", 900}}}};
    CHECK(rekey_service_audio_fades(file, {{"a", "main"}, {"b", ""}})
          == json{{"main", {{"fade_in_ms", 500}}}});
    CHECK(rekey_service_audio_fades(file, {}).empty());
}

TEST_CASE("audio fades follow the theme priority, tier by tier", "[model][audio]")
{
    using seventhslide::model::AudioFades;
    using seventhslide::model::resolve_audio_fades;
    const AudioFades output{300, 900, 400};
    const nlohmann::json service = {{"fade_out_ms", 2000}};
    const nlohmann::json file = {{"fade_out_ms", 5000}, {"on_play_pause", true}};
    const auto with = [&](std::vector<std::string> priority) {
        return resolve_audio_fades(output, service, file, priority);
    };
    // Item first: the file's, then the service's, then the output's.
    CHECK(with({"content", "service", "global"}) == AudioFades{300, 5000, 400, true});
    // Service first: its fade out over the file's.
    CHECK(with({"service", "content", "global"}) == AudioFades{300, 2000, 400, true});
    // Global first: the output's whole, whatever the others set.
    CHECK(with({"global", "content", "service"}) == output);
    // The service over the output, the file under both.
    CHECK(with({"service", "global", "content"}) == AudioFades{300, 2000, 400});
    // None given is the default order.
    CHECK(with({}) == with({"content", "service", "global"}));

    // The play/pause switch is a field like the rest: kept only as true or
    // false.
    CHECK(seventhslide::model::set_audio_fades({{"on_play_pause", 1}}).empty());
    CHECK(seventhslide::model::set_audio_fades({{"on_play_pause", false}})
          == nlohmann::json{{"on_play_pause", false}});
}

TEST_CASE("A stored canvas no output may declare reads as the reference canvas", "[model][output]")
{
    // Another computer's row, or a damaged one: what the editor refuses is
    // not read either, and a number no int holds is no cast.
    for (const char* stored : {R"({"canvas_width":1e300,"canvas_height":1080})",
                               R"({"canvas_width":5000000000,"canvas_height":1080})",
                               R"({"canvas_width":-5,"canvas_height":1080})",
                               R"({"canvas_width":100000,"canvas_height":100000})",
                               R"({"canvas_width":7681,"canvas_height":4320})"}) {
        INFO(stored);
        const auto oc = OutputConfig::from_dict(nlohmann::json::parse(stored));
        CHECK(oc.canvas_width == seventhslide::geom::k_reference_canvas.width);
        CHECK(oc.canvas_height == seventhslide::geom::k_reference_canvas.height);
    }
    const auto largest =
        OutputConfig::from_dict(nlohmann::json::parse(R"({"canvas_width":7680,"canvas_height":4320})"));
    CHECK(largest.canvas_width == 7680);
    CHECK(largest.canvas_height == 4320);
    const auto small =
        OutputConfig::from_dict(nlohmann::json::parse(R"({"canvas_width":1280,"canvas_height":720})"));
    CHECK(small.canvas_width == 1280);
    CHECK(small.canvas_height == 720);
}
