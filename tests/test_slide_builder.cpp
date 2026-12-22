#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/devsupport/flat_style.hpp>
#include <seventhslide/devsupport/scene_dump.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_resolver.hpp>

#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::devsupport::serialize_output_layout;
using seventhslide::model::OutputConfig;
using seventhslide::model::ThemeEntry;
using seventhslide::scene::SceneLineRole;
using seventhslide::scene::SceneMode;
using seventhslide::scene::build_scene_frame;
using seventhslide::build::BuildKind;
using seventhslide::build::SlideBuildInput;
using seventhslide::devsupport::bg_override_present_flags;
using seventhslide::build::build_slides;
using seventhslide::devsupport::overlay_nonempty_flags;
using seventhslide::build::pad_line_to_slide;
using seventhslide::build::set_empty_slides;
using seventhslide::model::ContentKind;
using seventhslide::theme::ThemeSelection;
using seventhslide::test::load_json;

namespace {

using seventhslide::test::oracle_dir;

/// A text theme whose Titles context holds one ``{song-title}`` box.
ThemeEntry titled_text_theme(std::string id)
{
    auto box = seventhslide::test::title_text_element();
    box.object.font_size = 64;

    ThemeEntry text;
    text.id = std::move(id);
    text.name = "Titles";
    text.style = seventhslide::test::style_with_titles(json::object(), {box});
    return text;
}

/// A one-slide Freeform item per deck, each holding a ``{title}`` = "Hello" box.
seventhslide::freeform::Document hello_document(const std::vector<std::string>& decks)
{
    auto doc = seventhslide::freeform::make_document("Welcome", decks);
    for (auto& deck : doc.decks) {
        seventhslide::freeform::Object text;
        text.type = seventhslide::freeform::ObjectType::Text;
        text.w = 100;
        text.h = 100;
        text.bold = true;
        text.text = "{title}";
        deck.slides[0].objects.push_back(text);
    }
    doc.fields["title"] = "Hello";
    seventhslide::freeform::normalize(doc);
    return doc;
}

} // namespace

TEST_CASE("pad_line_to_slide and set_empty_slides", "[session]")
{
    std::vector<int> m = {0, 1};
    pad_line_to_slide(m, 4, 1);
    REQUIRE(m == std::vector<int>{0, 1, 1, 1});
    pad_line_to_slide(m, 2, 1);
    REQUIRE(m == std::vector<int>{0, 1});

    seventhslide::build::OutputRuntime rt;
    rt.name = "X";
    set_empty_slides(rt, 3);
    REQUIRE(rt.slide_texts == std::vector<std::string>{""});
    REQUIRE(rt.line_to_slide == std::vector<int>{0, 0, 0});
    REQUIRE(rt.slide_count() == 1);
}

TEST_CASE("SlideBuilder song path matches the song fixtures", "[session][oracle]")
{
    const auto manifest = load_json(oracle_dir() / "manifest.json");
    ApproxTextMeasurer measurer;

    for (const auto& id_j : manifest.at("fixtures")) {
        const auto id = id_j.get<std::string>();
        INFO(id);
        const auto oracle = load_json(oracle_dir() / (id + ".json"));

        SlideBuildInput in;
        in.kind = BuildKind::Song;
        in.selection.kind = ContentKind::Song;
        in.song.lyrics = oracle.at("input").at("lyrics").get<std::string>();
        in.song.verse_order = oracle.at("input").value("verse_order", "");
        in.song.title = oracle.at("input").value("title", "");
        in.outputs.push_back(seventhslide::test::oc_from_oracle(oracle.at("outputs").at(0)));

        const auto built = build_slides(in, measurer);
        REQUIRE(built.kind == BuildKind::Song);
        REQUIRE(built.outputs.size() == 1);
        REQUIRE(built.player.total_lines == oracle.at("player").at("total_lines").get<int>());
        REQUIRE(built.player.all_lines
                == oracle.at("player").at("all_lines").get<std::vector<std::string>>());
        REQUIRE(built.player.all_line_labels
                == oracle.at("player").at("all_line_labels").get<std::vector<std::string>>());

        const auto& rt = built.outputs[0];
        const auto serialized = serialize_output_layout(
            in.outputs[0].name,
            in.outputs[0].canvas_width,
            in.outputs[0].canvas_height,
            rt.theme,
            rt.layout,
            overlay_nonempty_flags(rt),
            bg_override_present_flags(rt),
            built.player.total_lines);

        REQUIRE(serialized.at("groups") == oracle.at("outputs").at(0).at("groups"));
        REQUIRE(serialized.at("line_to_slide") == oracle.at("outputs").at(0).at("line_to_slide"));
        REQUIRE(serialized.at("verse_codes") == oracle.at("outputs").at(0).at("verse_codes"));
        REQUIRE(serialized.at("verse_indices") == oracle.at("outputs").at(0).at("verse_indices"));
        REQUIRE(serialized.at("all_lines") == oracle.at("outputs").at(0).at("all_lines"));
        REQUIRE(serialized.at("line_labels") == oracle.at("outputs").at(0).at("line_labels"));
        REQUIRE(serialized.at("overlay_nonempty")
                == oracle.at("outputs").at(0).at("overlay_nonempty"));
        REQUIRE(serialized.at("bg_override_present")
                == oracle.at("outputs").at(0).at("bg_override_present"));
    }
}

TEST_CASE("SlideBuilder applies theme cascade then layouts", "[session]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    seventhslide::test::set_look(oc, {{"font_size", 20}});
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    seventhslide::test::set_look(oc, {{"width_px", 1000}, {"height_px", 800}});
    oc.song_themes = {
        ThemeEntry{"t_big", "Big", seventhslide::test::flat_style({{"font_size", 72}, {"align", "left"}})},
    };
    oc.bg_themes = {
        ThemeEntry{"b1", "BG", {{"background_color", "#112233"}}},
    };
    oc.category_defaults = {{"song", {{"theme", "t_big"}, {"bg", "b1"}}}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.lyrics = "---[Verse:1]---\nHello world\n";
    in.song.verse_order = "v1";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    REQUIRE(built.outputs[0].theme.song.font_size == 72);
    REQUIRE(built.outputs[0].theme.background.color == "#112233");
    REQUIRE(in.outputs[0].song_themes[0].style.at("font_size") == 72);
    REQUIRE(built.player.total_lines >= 1);
}

TEST_CASE("SlideBuilder shows a song's chords in the key it is played in", "[session][chords]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    seventhslide::test::set_look(oc, {{"font_size", 20}, {"show_chords", true}});

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.key = "G";
    in.song.transpose = 2;
    in.song.lyrics = "---[Verse:1]---\n[G]Amazing [D/F#]grace\n[Em]how [break]sweet\n";
    in.song.verse_order = "v1";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    CHECK(built.player.all_line_chords
          == std::vector<std::string>{"[A]Amazing [E/G#]grace", "[F#m]how [break]sweet"});
    const auto& lines = built.outputs[0].layout.lines;
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].chord_text == "[A]Amazing [E/G#]grace");
    // The chords as written stay as they are.
    CHECK(in.song.lyrics.find("[G]Amazing [D/F#]grace") != std::string::npos);

    // Written with no key: moved from the key its chords suggest.
    in.song.key.clear();
    in.song.transpose = -2;
    const auto unkeyed = build_slides(in, measurer);
    CHECK(unkeyed.player.all_line_chords
          == std::vector<std::string>{"[F]Amazing [C/E]grace", "[Dm]how [break]sweet"});
}

TEST_CASE("SlideBuilder's line list has the chords as they sound beside a capo output",
          "[session][chords][capo]")
{
    // Written in G, played in A, a capo on 2. The musicians' output, listed
    // first and too small for the line, shows G shapes and splits it, so its
    // parts are the rows the line list and Save as Freeform read.
    const auto output = [](std::string id, int width, int height, bool capo) {
        OutputConfig oc;
        oc.name = id;
        oc.id = std::move(id);
        oc.canvas_width = 1920;
        oc.canvas_height = 1080;
        json look = {{"font_size", 20}, {"show_chords", true}, {"width_px", width}, {"height_px", height}};
        if (capo) {
            look["chord_shapes"] = "capo";
        }
        seventhslide::test::set_look(oc, look);
        return oc;
    };
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.key = "G";
    in.song.transpose = 2;
    in.song.capo = 2;
    in.song.lyrics = "---[Verse:1]---\n[G]Amazing [D]grace how [C]sweet the [G]sound\n";
    in.song.verse_order = "v1";
    in.outputs = {output("out-musicians", 150, 45, true), output("out-band", 1000, 800, false)};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 2);
    REQUIRE(built.player.all_line_chords.size() > 1);
    std::string rows;
    for (const auto& row : built.player.all_line_chords) {
        rows += row + " ";
    }
    CHECK(rows.find("[A]Amazing") != std::string::npos);
    CHECK(rows.find("[E]grace") != std::string::npos);
    CHECK(rows.find("[G]") == std::string::npos);
    CHECK(rows.find("[C]") == std::string::npos);
    // The musicians still see the shapes.
    const auto& shapes = built.outputs[0].layout.lines.front().chords.items;
    REQUIRE_FALSE(shapes.empty());
    CHECK(shapes.front().cell.chord == "G");
    // Both outputs' lines hold the chords as they sound.
    CHECK(built.outputs[1].layout.lines.front().chord_text.starts_with("[A]Amazing [E]grace"));
}

TEST_CASE("SlideBuilder song title_slide overlays", "[session][title]")
{
    const ThemeEntry text = titled_text_theme("t1");

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    oc.category_defaults = json{{"song", {{"theme", "t1"}}}};
    oc.song_themes = {text};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\n";
    in.song.verse_order = "";  // empty -> implicit title slide
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    REQUIRE(built.outputs[0].layout.groups.size() >= 1);
    REQUIRE(built.outputs[0].layout.groups[0].is_title);
    REQUIRE(built.outputs[0].slide_overlays.size()
            == built.outputs[0].layout.groups.size());
    REQUIRE_FALSE(built.outputs[0].slide_overlays[0].empty());
    REQUIRE(built.outputs[0].slide_overlays[0].boxes.size() == 1);
    REQUIRE(seventhslide::model::plain_text(built.outputs[0].slide_overlays[0].boxes[0].lines[0])
            == "A Mighty Fortress");
    // Non-title slides stay without the title overlay.
    for (std::size_t i = 1; i < built.outputs[0].slide_overlays.size(); ++i) {
        REQUIRE(built.outputs[0].slide_overlays[i].empty());
    }
}

TEST_CASE("title slide shows upcoming lyrics when the theme overlay is off", "[session][title]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    seventhslide::test::set_look(oc, {{"box_x", 100}, {"box_y", 200}, {"width_px", 1600}, {"height_px", 500}, {"font_size", 48}, {"follow_lines", 4}, {"title_slide_show_lines", true}, {"fluid_slides", true}, {"other_lines", {{"color", "#888888"}}}});

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\n---[Verse:2]---\nLine three\n";
    in.song.verse_order = "";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    REQUIRE(built.outputs[0].layout.groups.size() >= 1);
    const auto& title = built.outputs[0].layout.groups[0];
    REQUIRE(title.is_title);
    REQUIRE(title.active_count == 0);
    REQUIRE(title.indices.size() >= 2);
    REQUIRE(built.outputs[0].slide_overlays[0].empty());

    seventhslide::scene::SceneFrameRequest req{
        built.outputs[0], SceneMode::Song, 1920, 1080, 0, {},
    };
    req.measurer = &measurer;
    const auto frame = build_scene_frame(req);
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() >= 2);
    for (const auto& line : frame.text->lines) {
        REQUIRE(line.role == SceneLineRole::Follow);
    }
}

TEST_CASE("a theme with its title design switched off paints no title overlay", "[session][title]")
{
    ThemeEntry text = titled_text_theme("t1");

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    oc.category_defaults = json{{"song", {{"theme", "t1"}}}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\n";
    in.song.verse_order = "";  // the song asks for a title slide

    ApproxTextMeasurer measurer;

    text.style["show_title_slides"] = false;
    oc.song_themes = {text};
    in.outputs = {oc};
    const auto off = build_slides(in, measurer);
    REQUIRE(off.outputs.size() == 1);
    // The cue is the song's, so it stays; the design simply does not paint.
    REQUIRE(off.outputs[0].layout.groups[0].is_title);
    for (const auto& overlay : off.outputs[0].slide_overlays) {
        REQUIRE(overlay.empty());
    }

    // The switch is not a delete: the same theme, switched back on, still has
    // its title design to paint.
    text.style["show_title_slides"] = true;
    oc.song_themes = {text};
    in.outputs = {oc};
    const auto on = build_slides(in, measurer);
    REQUIRE(on.outputs[0].layout.groups[0].is_title);
    REQUIRE_FALSE(on.outputs[0].slide_overlays[0].empty());
    REQUIRE(seventhslide::model::plain_text(on.outputs[0].slide_overlays[0].boxes[0].lines[0]) == "A Mighty Fortress");
}

TEST_CASE("switching a title design off is one output's business", "[session][title]")
{
    // Two outputs, two theme libraries, one line cursor. The output that keeps
    // its title design still paints it; the one that switched its own off does
    // not - and the slides stay in step, because the cue is the song's.
    ThemeEntry main_text = titled_text_theme("t1");
    ThemeEntry stage_text = titled_text_theme("t2");
    stage_text.style["show_title_slides"] = false;

    OutputConfig main_oc;
    main_oc.name = "Main";
    main_oc.id = "out-main";
    main_oc.canvas_width = 1920;
    main_oc.canvas_height = 1080;
    main_oc.category_defaults = json{{"song", {{"theme", "t1"}}}};
    main_oc.song_themes = {main_text};

    OutputConfig stage_oc = main_oc;
    stage_oc.name = "Stage";
    stage_oc.id = "out-stage";
    stage_oc.category_defaults = json{{"song", {{"theme", "t2"}}}};
    stage_oc.song_themes = {stage_text};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\n";
    in.song.verse_order = "";
    in.outputs = {main_oc, stage_oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 2);
    for (const auto& rt : built.outputs) {
        REQUIRE_FALSE(rt.layout.groups.empty());
        REQUIRE(rt.layout.groups[0].is_title);
    }
    REQUIRE_FALSE(built.outputs[0].slide_overlays[0].empty());
    REQUIRE(built.outputs[1].slide_overlays[0].empty());
    REQUIRE(built.outputs[0].line_to_slide == built.outputs[1].line_to_slide);
}

TEST_CASE("SlideBuilder compiles a Freeform document", "[session]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";

    SlideBuildInput in;
    in.kind = BuildKind::Freeform;
    in.selection.kind = ContentKind::Freeform;
    in.freeform.document = hello_document({"out-main"});
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.kind == BuildKind::Freeform);
    REQUIRE(built.player.total_lines == 1);
    REQUIRE(built.player.all_line_labels == std::vector<std::string>{"1"});
    REQUIRE(built.outputs.size() == 1);
    REQUIRE(built.outputs[0].slide_count() == 1);
    // Freeform art is the compiled object stack; slide_overlays stays for
    // song / bible title overlays only.
    REQUIRE(built.outputs[0].slide_overlays[0].empty());
    REQUIRE(seventhslide::model::plain_text(built.outputs[0].compiled_slides[0].objects[0].text->lines[0]) == "Hello");
}

TEST_CASE("SlideBuilder bible and empty kinds", "[session]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    seventhslide::test::set_look(oc, {{"show_bible_text", true}, {"bible_text_box_width", 800}, {"bible_text_box_height", 400}, {"bible_main_font_size", 40}, {"bible_main_font_family", "Helvetica"}});

    SlideBuildInput bible_in;
    bible_in.kind = BuildKind::Bible;
    bible_in.selection.kind = ContentKind::Bible;
    bible_in.bible.chapter = 3;
    bible_in.bible.verses = {{16, "For God so loved the world."}};
    bible_in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto bible = build_slides(bible_in, measurer);
    REQUIRE(bible.kind == BuildKind::Bible);
    REQUIRE(bible.player.total_lines >= 1);
    REQUIRE_FALSE(bible.outputs[0].slide_texts.empty());
    REQUIRE(bible.player.all_line_labels[0] == "3:16");

    SlideBuildInput empty_in;
    empty_in.kind = BuildKind::Empty;
    empty_in.outputs = {oc};
    const auto empty = build_slides(empty_in, measurer);
    REQUIRE(empty.player.total_lines == 0);
    REQUIRE(empty.outputs[0].slide_count() == 0);
    // An empty build still resolves each output.
    REQUIRE(empty.outputs[0].name == oc.name);
}

TEST_CASE("SlideBuilder theme chips resolve per-slide styles", "[session][theme_chips]")
{
    using seventhslide::model::ThemeEntry;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    seventhslide::test::set_look(oc, {{"font_size", 48}});
    oc.song_themes = {
        ThemeEntry{"t-a", "A", seventhslide::test::flat_style({{"font_size", 32}})},
        ThemeEntry{"t-b", "B", seventhslide::test::flat_style({{"font_size", 64}})},
    };
    oc.bg_themes = {
        ThemeEntry{"b-a", "BA", {{"background_color", "#111111"}}},
        ThemeEntry{"b-b", "BB", {{"background_color", "#222222"}}},
    };

    json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 v1 TH2 c1"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}, {"bg", "b-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}, {"bg", "b-b"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:1]---\nHello friends tonight\n\n---[Chorus:1]---\nChorus of the song\n";
    in.song.verse_order = "TH1 v1 TH2 c1";
    in.song.title = "Test";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.kind == BuildKind::Song);
    REQUIRE_FALSE(built.outputs.empty());
    const auto& rt = built.outputs.front();
    const int slides = rt.slide_count();
    REQUIRE(slides >= 2);
    REQUIRE(rt.segment_themes.size() == 2);
    REQUIRE(rt.theme_for_slide(0).song.font_size == 32);
    REQUIRE(rt.theme_for_slide(slides - 1).song.font_size == 64);
    REQUIRE(rt.theme_for_slide(0).background.color == "#111111");
    REQUIRE(rt.theme_for_slide(slides - 1).background.color == "#222222");
}

TEST_CASE("A verse either side of a theme chip is two sections", "[session][theme_chips][indicator]")
{
    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.song_themes = {ThemeEntry{"t-a", "A", seventhslide::test::flat_style({{"font_size", 32}})}};
    json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "v3 TH1 v3"},
                           {"chips", {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:3]---\nThree\n";
    in.song.verse_order = "v3 TH1 v3";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE_FALSE(built.outputs.empty());
    const auto& rt = built.outputs.front();
    REQUIRE(rt.verse_codes == std::vector<std::string>{"v3", "v3"});
    REQUIRE(rt.verse_indices == std::vector<int>{0, 1});
    REQUIRE(rt.slide_count() == 2);

    const auto items = seventhslide::scene::build_indicator_items(rt, 1);
    REQUIRE(items.size() == 2);
    CHECK(items[0].label == "V3");
    CHECK_FALSE(items[0].active);
    CHECK(items[1].label == "V3");
    CHECK(items[1].active);
}

// A theme change takes what the one before it played with where it sets
// nothing (Previous), and leaves a theme to the service where it says Above.
TEST_CASE("SlideBuilder theme chips follow the change before them", "[session][theme_chips]")
{
    using seventhslide::model::ThemeEntry;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    seventhslide::test::set_look(oc, {{"font_size", 48}});
    oc.song_themes = {
        ThemeEntry{"t-a", "A", seventhslide::test::flat_style({{"font_size", 32}})},
        ThemeEntry{"t-b", "B", seventhslide::test::flat_style({{"font_size", 64}})},
    };
    oc.bg_themes = {
        ThemeEntry{"b-a", "BA", {{"background_color", "#111111"}}},
        ThemeEntry{"b-s", "BS", {{"background_color", "#333333"}}},
    };

    // TH2 changes the text and keeps TH1's background; TH3 keeps TH2's text
    // and hands the background back to the service.
    const json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 v1 TH2 c1 TH3 v2"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}, {"bg", "b-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}}}}}}},
                             {"TH3", {{"out-main", {{"song", {{"bg", "@above"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.selection.service_themes = seventhslide::theme::service_themes_from_json(
        {{"out-main", {{"song", {{"bg", "b-s"}}}}}});
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:1]---\nHello friends tonight\n\n---[Chorus:1]---\nChorus of the "
                     "song\n\n---[Verse:2]---\nAnother verse here\n";
    in.song.verse_order = "TH1 v1 TH2 c1 TH3 v2";
    in.song.title = "Test";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE_FALSE(built.outputs.empty());
    const auto& rt = built.outputs.front();
    REQUIRE(rt.segment_themes.size() == 3);
    CHECK(rt.segment_themes[0].song.font_size == 32);
    CHECK(rt.segment_themes[0].background.color == "#111111");
    CHECK(rt.segment_themes[1].song.font_size == 64);
    CHECK(rt.segment_themes[1].background.color == "#111111");
    CHECK(rt.segment_themes[2].song.font_size == 64);
    CHECK(rt.segment_themes[2].background.color == "#333333");
}

TEST_CASE("follow lines display past a theme chip", "[session][theme_chips][follow]")
{
    using seventhslide::model::ThemeEntry;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    json look = {{"box_x", 100}, {"box_y", 200}, {"width_px", 1600}, {"height_px", 800},
                 {"font_size", 48}, {"follow_lines", 1}, {"fluid_slides", true},
                 {"other_lines", {{"color", "#888888"}}}, {"highlight_color", "#ffffff"}};
    look["elements"] = seventhslide::devsupport::elements_from_flat_style(look).to_json();
    oc.song_themes = {
        ThemeEntry{"t-a", "A", look},
        ThemeEntry{"t-b", "B", look},
    };

    json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 v1 TH2 v2"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:1]---\nFirst line\nSecond line\n---[Verse:2]---\nThird line\nFourth line\n";
    in.song.verse_order = "TH1 v1 TH2 v2";
    in.song.title = "Test";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    const auto& rt = built.outputs.front();
    REQUIRE_FALSE(rt.layout.groups.empty());
    const auto& first = rt.layout.groups.front();
    REQUIRE_FALSE(first.is_title);
    REQUIRE(first.active_count == 1);
    REQUIRE(first.indices.size() >= 3);

    bool saw_next_theme_line = false;
    for (int idx : first.indices) {
        if (idx < 0 || idx >= static_cast<int>(rt.layout.lines.size())) {
            continue;
        }
        if (rt.layout.lines[static_cast<std::size_t>(idx)].text.find("Third")
            != std::string::npos) {
            saw_next_theme_line = true;
        }
    }
    REQUIRE(saw_next_theme_line);

    seventhslide::scene::SceneFrameRequest req{
        rt, SceneMode::Song, 1920, 1080, 0, {},
    };
    req.measurer = &measurer;
    const auto frame = build_scene_frame(req);
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() >= 3);
    REQUIRE(frame.text->lines.front().role == SceneLineRole::Active);
    bool saw_follow_from_next_theme = false;
    for (std::size_t i = 1; i < frame.text->lines.size(); ++i) {
        REQUIRE(frame.text->lines[i].role == SceneLineRole::Follow);
        if (seventhslide::model::plain_text(frame.text->lines[i].runs).find("Third")
            != std::string::npos) {
            saw_follow_from_next_theme = true;
        }
    }
    REQUIRE(saw_follow_from_next_theme);
}

TEST_CASE("title upcoming lines display past a theme chip", "[session][theme_chips][follow]")
{
    using seventhslide::model::ThemeEntry;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    json look = {{"box_x", 100}, {"box_y", 200}, {"width_px", 1600}, {"height_px", 800},
                 {"font_size", 48}, {"follow_lines", 2}, {"title_slide_show_lines", true},
                 {"other_lines", {{"color", "#888888"}}}};
    auto design = seventhslide::devsupport::elements_from_flat_style(look);
    design.titles.clear();
    look["elements"] = design.to_json();
    oc.song_themes = {
        ThemeEntry{"t-a", "A", look},
        ThemeEntry{"t-b", "B", look},
    };

    json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 t1 TH2 v1"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:1]---\nHello after the title\nAnd another line\n";
    in.song.verse_order = "TH1 t1 TH2 v1";
    in.song.title = "Test";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    const auto& rt = built.outputs.front();
    REQUIRE_FALSE(rt.layout.groups.empty());
    const auto& title = rt.layout.groups.front();
    REQUIRE(title.is_title);
    REQUIRE(title.active_count == 0);
    REQUIRE(title.indices.size() >= 2);

    seventhslide::scene::SceneFrameRequest req{
        rt, SceneMode::Song, 1920, 1080, 0, {},
    };
    req.measurer = &measurer;
    const auto frame = build_scene_frame(req);
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() >= 2);
    for (const auto& line : frame.text->lines) {
        REQUIRE(line.role == SceneLineRole::Follow);
    }
}

TEST_CASE("A theme showing its active lines only shows none after them", "[session][theme_chips][follow]")
{
    using seventhslide::theme::ElementBinding;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    json look = {{"width_px", 1600}, {"height_px", 800}, {"font_size", 48}, {"follow_lines", 2},
                 {"active_lines_only", true}, {"fluid_slides", true},
                 {"title_slide_show_lines", true}, {"other_lines", {{"color", "#888888"}}},
                 {"active_line", {{"color", "#ffcc00"}}}};
    auto design = seventhslide::devsupport::elements_from_flat_style(look);
    design.titles.clear();
    design.song.push_back(seventhslide::theme::make_element(
        seventhslide::freeform::ObjectType::Text, ElementBinding::Upcoming, "te_next", {1920, 1080}));
    look["elements"] = design.to_json();
    oc.song_themes = {seventhslide::model::ThemeEntry{"t-a", "A", look},
                      seventhslide::model::ThemeEntry{"t-b", "B", look}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "Test";
    in.song.lyrics = "---[Verse:1]---\nOne\nTwo\nThree\n---[Verse:2]---\nFour\nFive\n";
    in.song.verse_order = "TH1 t1 v1 TH2 v2";
    in.song.theme_map = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 t1 v1 TH2 v2"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}}}}}}}}}}})}};
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    const auto& rt = built.outputs.front();
    const auto shown_on = [&](std::size_t slide) {
        std::vector<std::string> out;
        for (const int idx : rt.layout.groups.at(slide).indices) {
            out.push_back(rt.layout.lines.at(static_cast<std::size_t>(idx)).text);
        }
        return out;
    };
    // The title slide borrows the first slide's lines, and no more.
    REQUIRE(rt.layout.groups.size() == 4);
    CHECK(shown_on(0) == std::vector<std::string>{"One", "Two"});
    CHECK(shown_on(1) == std::vector<std::string>{"One", "Two"});
    CHECK(shown_on(2) == std::vector<std::string>{"Three"});
    CHECK(shown_on(3) == std::vector<std::string>{"Four", "Five"});
    // The other lines' type is not used: the title's lines look as they will.
    CHECK(rt.theme.song.other_lines.color == "#ffcc00");

    seventhslide::scene::SceneFrameRequest req{rt, SceneMode::Song, 1920, 1080, 1, {}};
    req.measurer = &measurer;
    const auto frame = build_scene_frame(req);
    REQUIRE(frame.text);
    CHECK(frame.text->lines.size() == 2);
    const auto next = std::ranges::find(frame.objects, "te_next", &seventhslide::scene::SceneObject::id);
    REQUIRE(next != frame.objects.end());
    REQUIRE(next->text);
    REQUIRE(next->text->lines.size() == 1);
    CHECK(seventhslide::model::plain_text(next->text->lines.front()) == "Three");

    // The title's theme decides what it borrows, whatever the next slide's shows.
    auto filling = look;
    filling["active_lines_only"] = false;
    in.outputs[0].song_themes[1].style = filling;
    in.song.verse_order = "TH1 t1 TH2 v1";
    in.song.theme_map["arrangements"][0]["order"] = "TH1 t1 TH2 v1";
    const auto mixed = build_slides(in, measurer);
    const auto& groups = mixed.outputs.front().layout.groups;
    REQUIRE(groups.size() >= 2);
    REQUIRE(groups[0].is_title);
    CHECK(groups[0].indices.size() == 2);
    CHECK(groups[1].indices.size() == 3);
}

TEST_CASE("A title design's boxes keep their paragraphs and words' effects", "[session][title]")
{
    ApproxTextMeasurer measurer;
    auto title = seventhslide::test::title_text_element();
    title.object.paragraph.margins.left = 12;
    title.object.paragraph.grow_to_fit = true;
    title.object.effects.text_outline = {.color = "#123456", .width = 2};
    ThemeEntry titled = titled_text_theme("t1");
    titled.style = seventhslide::test::style_with_titles(json::object(), {title});

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.category_defaults = json{{"song", {{"theme", "t1"}}}};
    oc.song_themes = {titled};
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "Hope";
    in.song.lyrics = "---[Verse:1]---\nOne\n";
    in.outputs = {oc};
    const auto built = build_slides(in, measurer);
    seventhslide::scene::SceneFrameRequest req{built.outputs.front(), SceneMode::Song, 1920, 1080, 0, {}};
    req.measurer = &measurer;
    const auto frame = build_scene_frame(req);
    REQUIRE(frame.overlay.boxes.size() == 1);
    const auto& box = frame.overlay.boxes.front();
    CHECK(box.paragraph == title.object.paragraph);
    CHECK(box.effects == title.object.effects);
    REQUIRE(box.layout);
    CHECK(box.layout->font_scale > 1.0);
}

TEST_CASE("paging does not mix active lines across a theme chip", "[session][theme_chips]")
{
    using seventhslide::model::ThemeEntry;

    OutputConfig oc;
    oc.name = "Main";
    oc.id = "out-main";
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    seventhslide::test::set_look(oc, {{"width_px", 1600}, {"height_px", 800}, {"font_size", 48}, {"follow_lines", 0}, {"fluid_slides", true}});
    oc.song_themes = {
        ThemeEntry{"t-a", "A", {{"font_size", 48}}},
        ThemeEntry{"t-b", "B", {{"font_size", 48}}},
    };

    json pack = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", "TH1 v1 TH2 v2"},
                           {"chips",
                            {{"TH1", {{"out-main", {{"song", {{"theme", "t-a"}}}}}}},
                             {"TH2", {{"out-main", {{"song", {{"theme", "t-b"}}}}}}}}}}})}};

    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.theme_map = pack;
    in.song.lyrics = "---[Verse:1]---\nFirst line\n---[Verse:2]---\nSecond line\n";
    in.song.verse_order = "TH1 v1 TH2 v2";
    in.outputs = {oc};

    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    const auto& rt = built.outputs.front();
    REQUIRE(rt.layout.groups.size() >= 2);
    REQUIRE(rt.layout.groups.front().indices.size() == 1);
    REQUIRE(rt.layout.lines[static_cast<std::size_t>(rt.layout.groups.front().indices[0])].text
            == "First line");
}

namespace {

/// Whether the slide ``rt`` shows at cursor ``row`` has a line containing ``text``.
[[nodiscard]] bool slide_at_row_shows(const seventhslide::build::OutputRuntime& rt, int row,
                                      const std::string& text)
{
    const int slide = rt.line_to_slide.at(static_cast<std::size_t>(row));
    for (const int idx : rt.layout.groups.at(static_cast<std::size_t>(slide)).indices) {
        if (rt.layout.lines.at(static_cast<std::size_t>(idx)).text.find(text)
            != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// Each slide's lines, as layout has them.
[[nodiscard]] std::vector<std::vector<std::string>> slide_lines(
    const seventhslide::build::OutputRuntime& rt)
{
    std::vector<std::vector<std::string>> out;
    for (const auto& group : rt.layout.groups) {
        auto& slide = out.emplace_back();
        for (const int idx : group.indices) {
            slide.push_back(rt.layout.lines.at(static_cast<std::size_t>(idx)).text);
        }
    }
    return out;
}

[[nodiscard]] OutputConfig song_box(std::string id, int width_px, int lines_high)
{
    OutputConfig oc;
    oc.id = id;
    oc.name = std::move(id);
    seventhslide::test::set_look(oc, {{"width_px", width_px}, {"height_px", lines_high * 58}, {"font_size", 48}});
    return oc;
}

/// Have ``oc``'s song and Bible themes show the slides of output ``id``.
void show_slides_of(OutputConfig& oc, const std::string& id)
{
    seventhslide::test::set_look(oc, {{"slide_breaks_from", id}});
}

/// Output "stage", a line a slide, with a song theme "own" that breaks its own
/// slides and one "led" that shows output "main"'s.
[[nodiscard]] OutputConfig stage_with_own_and_led()
{
    auto stage = song_box("stage", 1800, 1);
    auto led = stage;
    show_slides_of(led, "main");
    stage.song_themes.front().id = "own";
    stage.song_themes.push_back(led.song_themes.front());
    stage.song_themes.back().id = "led";
    return stage;
}

/// A song's theme map whose chips TH1, TH2, ... in ``order`` pick ``themes``
/// on output "stage".
[[nodiscard]] json stage_theme_chips(const std::string& order, const std::vector<std::string>& themes)
{
    json chips = json::object();
    for (std::size_t i = 0; i < themes.size(); ++i) {
        chips["TH" + std::to_string(i + 1)] = {{"stage", {{"song", {{"theme", themes[i]}}}}}};
    }
    json arrangement = {{"id", "a1"}, {"name", "Default"}, {"order", order}, {"chips", chips}};
    return {{"active", "a1"}, {"arrangements", json::array({std::move(arrangement)})}};
}

}  // namespace

// One cursor drives every output, so every output must walk the same
// rows. Grouping them differently (4 lines a slide here, 2 there) is the
// intended feature; splitting a line for one box used to give that output
// extra rows, and the others then showed different lyrics at the same row.
TEST_CASE("Song outputs walk the same rows when one box splits a long line", "[slides][song]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\nLine one\nThis is a very long line of lyrics that will "
                     "certainly not fit in the small lower third box at all, it keeps going "
                     "and going and going.\nLine three\nLine four\nLine five";
    in.outputs = {song_box("big", 1800, 4), song_box("small", 900, 2)};
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 2);
    const auto& big = built.outputs[0];
    const auto& small = built.outputs[1];

    // The small box needs the long line in parts, so there are more rows than
    // lyric lines; the big box shows it whole and holds it across those rows.
    const int rows = built.player.total_lines;
    REQUIRE(rows > 5);
    REQUIRE(static_cast<int>(big.line_to_slide.size()) == rows);
    REQUIRE(static_cast<int>(small.line_to_slide.size()) == rows);
    REQUIRE(big.layout.lines.size() == 5);

    for (int r = 0; r < rows; ++r) {
        const auto& row = built.player.all_lines[static_cast<std::size_t>(r)];
        INFO("row " << r << ": " << row);
        CHECK(slide_at_row_shows(big, r, row));
        CHECK(slide_at_row_shows(small, r, row));
    }
    CHECK(built.player.all_lines.back() == "Line five");
}

TEST_CASE("A chord-only line keeps its row on outputs that hide chords", "[slides][song]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\nFirst line\n[G] [D] [Em]\nSecond line";
    auto stage = song_box("stage", 1800, 1);
    seventhslide::test::set_look(stage, {{"show_chords", true}});
    auto main = song_box("main", 1800, 1);  // one line a slide, chords hidden
    in.outputs = {stage, main};
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 2);

    // The stage shows the instrumental line as its own row; the main screen
    // stays on "First line" for it rather than skipping ahead.
    REQUIRE(built.player.total_lines == 3);
    const auto& main_rt = built.outputs[1];
    REQUIRE(main_rt.line_to_slide.size() == 3);
    REQUIRE(main_rt.layout.lines.size() == 2);
    CHECK(main_rt.line_to_slide[1] == main_rt.line_to_slide[0]);
    CHECK(slide_at_row_shows(main_rt, 2, "Second line"));
    CHECK(built.outputs[0].line_to_slide[1] != built.outputs[0].line_to_slide[0]);
}

// An output set to show another's slide breaks shows exactly its slides, and
// has no say in where any output's slides break.
TEST_CASE("A song output shows the slides of the output it takes its breaks from",
          "[slides][song][slide_breaks]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    // An empty order opens with a title slide.
    in.song.verse_order = GENERATE(std::string("v1 c1"), std::string());
    in.song.lyrics = "---[Verse:1]---\nLine one\nThis is a very long line of lyrics that will "
                     "certainly not fit in the small lower third box at all, it keeps going "
                     "and going and going.\nLine three\n---[Chorus:1]---\nLine four\nLine five";
    const auto main = song_box("main", 1800, 2);
    auto stage = song_box("stage", 600, 1);

    in.outputs = {main};
    const auto alone = build_slides(in, measurer);
    in.outputs = {main, stage};
    const auto own = build_slides(in, measurer);
    show_slides_of(stage, "main");
    in.outputs = {stage, main};
    const auto led = build_slides(in, measurer);

    // Breaking its own, the narrow stage cuts the long line into parts that
    // the main screen walks too.
    REQUIRE(own.player.total_lines > alone.player.total_lines);
    CHECK_FALSE(own.outputs[1].follows_breaks(0));

    const auto& stage_rt = led.outputs[0];
    const auto& main_rt = led.outputs[1];
    CHECK(led.player.all_lines == alone.player.all_lines);
    CHECK(main_rt.layout.groups == alone.outputs[0].layout.groups);
    CHECK(main_rt.line_to_slide == alone.outputs[0].line_to_slide);
    CHECK_FALSE(main_rt.follows_breaks(0));
    CHECK(stage_rt.follows_breaks(0));
    CHECK(stage_rt.line_to_slide == main_rt.line_to_slide);
    CHECK(slide_lines(stage_rt) == slide_lines(main_rt));
    REQUIRE(stage_rt.layout.groups.size() == main_rt.layout.groups.size());
    for (std::size_t g = 0; g < main_rt.layout.groups.size(); ++g) {
        CHECK(stage_rt.layout.groups[g].is_title == main_rt.layout.groups[g].is_title);
    }

    // One that takes its breaks from an output not built (off here), from
    // one that follows it back, or from one that shows no lyrics, breaks its
    // own.
    in.outputs = {stage};
    CHECK_FALSE(build_slides(in, measurer).outputs[0].follows_breaks(0));
    auto other = main;
    show_slides_of(other, "stage");
    in.outputs = {stage, other};
    CHECK_FALSE(build_slides(in, measurer).outputs[0].follows_breaks(0));
    auto hidden = main;
    seventhslide::test::set_look(hidden, {{"show_lyrics", false}});
    in.outputs = {stage, hidden};
    const auto unled = build_slides(in, measurer);
    CHECK_FALSE(unled.outputs[0].follows_breaks(0));
    CHECK(unled.outputs[0].line_to_slide != unled.outputs[1].line_to_slide);
}

TEST_CASE("An output shows the slides at the end of a chain of outputs", "[slides][song][slide_breaks]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\nLine three\nLine four";
    auto band = song_box("band", 1800, 1);
    auto stage = song_box("stage", 1800, 4);
    auto main = song_box("main", 1800, 2);
    show_slides_of(band, "stage");
    show_slides_of(stage, "main");
    // A theme copied from another output may name its own.
    show_slides_of(main, "main");
    in.outputs = {band, stage, main};
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs[2].slide_count() == 2);
    CHECK_FALSE(built.outputs[2].follows_breaks(0));
    CHECK(slide_lines(built.outputs[0]) == slide_lines(built.outputs[2]));
    CHECK(slide_lines(built.outputs[1]) == slide_lines(built.outputs[2]));

    // Main shows no lyrics: Stage breaks its own, and Band shows those.
    seventhslide::test::set_look(in.outputs[2], {{"show_lyrics", false}});
    const auto two = build_slides(in, measurer);
    CHECK_FALSE(two.outputs[1].follows_breaks(0));
    CHECK(two.outputs[0].follows_breaks(0));
    CHECK(two.outputs[0].slide_count() == 1);
    CHECK(slide_lines(two.outputs[0]) == slide_lines(two.outputs[1]));

    // A loop: each breaks its own.
    in.outputs = {band, stage, main};
    show_slides_of(in.outputs[2], "stage");
    for (const auto& rt : build_slides(in, measurer).outputs) {
        CHECK_FALSE(rt.follows_breaks(0));
    }
}

TEST_CASE("A song output stays on another's empty slide until it has a line of its own",
          "[slides][song][slide_breaks][theme_chips][chords]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.lyrics = "---[Verse:1]---\nFirst line\n[G] [D] [Em]\n"
                     "---[Verse:2]---\n[G] [D] [Em]\nSecond line";
    in.song.verse_order = "TH1 v1 TH2 v2";
    in.song.theme_map = stage_theme_chips(in.song.verse_order, {"led", "own"});
    auto main = song_box("main", 1800, 1);
    seventhslide::test::set_look(main, {{"show_chords", true}});
    in.outputs = {stage_with_own_and_led(), main};
    const auto built = build_slides(in, measurer);
    CHECK(slide_lines(built.outputs[0])
          == std::vector<std::vector<std::string>>{{"First line"}, {}, {"Second line"}});
    CHECK(built.outputs[0].line_to_slide == std::vector<int>{0, 1, 1, 2});
}

TEST_CASE("A song output shows another's slides while its theme says so",
          "[slides][song][slide_breaks][theme_chips]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.lyrics = "---[Verse:1]---\nA one\nA two\nA three\nA four\n"
                     "---[Verse:2]---\nB one\nB two\nB three\nB four\n"
                     "---[Verse:3]---\nC one\nC two\nC three\nC four";
    in.song.verse_order = "TH1 v1 TH2 v2 TH3 v3";
    in.song.theme_map = stage_theme_chips(in.song.verse_order, {"own", "led", "own"});
    in.outputs = {stage_with_own_and_led(), song_box("main", 1800, 4)};
    const auto built = build_slides(in, measurer);
    const auto& stage_rt = built.outputs[0];
    CHECK(slide_lines(stage_rt)
          == std::vector<std::vector<std::string>>{{"A one"}, {"A two"}, {"A three"}, {"A four"},
                                                   {"B one", "B two", "B three", "B four"},
                                                   {"C one"}, {"C two"}, {"C three"}, {"C four"}});
    CHECK(stage_rt.line_to_slide == std::vector<int>{0, 1, 2, 3, 4, 4, 4, 4, 5, 6, 7, 8});
    CHECK(built.outputs[1].line_to_slide == std::vector<int>{0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2});
    CHECK_FALSE(stage_rt.follows_breaks(3));
    CHECK(stage_rt.follows_breaks(4));
    CHECK_FALSE(stage_rt.follows_breaks(5));
}

TEST_CASE("A song output showing another's slides splits a line where that one does",
          "[slides][song][slide_breaks]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\nLine one\nThis is a very long line of lyrics that will "
                     "certainly not fit in the small lower third box at all, it keeps going "
                     "and going and going.\nLine three\nLine four\nLine five";
    auto stage = song_box("stage", 1800, 4);
    show_slides_of(stage, "main");

    SECTION("the one it shows splits it: it shows the parts, on that one's slides")
    {
        in.outputs = {song_box("main", 600, 1), stage};
        const auto built = build_slides(in, measurer);
        const auto& main_rt = built.outputs[0];
        const auto& stage_rt = built.outputs[1];
        REQUIRE(main_rt.layout.lines.size() > 5);
        CHECK(stage_rt.layout.lines.size() == main_rt.layout.lines.size());
        CHECK(slide_lines(stage_rt) == slide_lines(main_rt));
    }
    SECTION("another output splits it: it shows it whole, as the one it shows does")
    {
        in.outputs = {song_box("main", 1800, 4), song_box("narrow", 600, 1), stage};
        const auto built = build_slides(in, measurer);
        const auto& main_rt = built.outputs[0];
        const auto& stage_rt = built.outputs[2];
        REQUIRE(built.player.total_lines > 5);
        REQUIRE(main_rt.layout.lines.size() == 5);
        CHECK(stage_rt.layout.lines.size() == 5);
        CHECK(slide_lines(stage_rt) == slide_lines(main_rt));
        CHECK(stage_rt.line_to_slide == main_rt.line_to_slide);
    }
}

TEST_CASE("A song output showing another's slides shows its own chords on them",
          "[slides][song][slide_breaks][chords]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\n[G]First line\n[G] [D] [Em]\nSecond line";
    auto band = song_box("band", 1800, 1);
    seventhslide::test::set_look(band, {{"show_chords", true}});
    show_slides_of(band, "main");
    in.outputs = {song_box("main", 1800, 1), band};
    const auto built = build_slides(in, measurer);
    const auto& main_rt = built.outputs[0];
    const auto& band_rt = built.outputs[1];

    // The chords-alone line is a row only where an output breaking its own
    // shows it: the band screen leaves it out.
    CHECK(built.player.total_lines == 2);
    REQUIRE(band_rt.layout.lines.size() == 2);
    CHECK(band_rt.layout.lines[0].has_chord_layout);
    CHECK_FALSE(main_rt.layout.lines[0].has_chord_layout);
    CHECK(band_rt.line_to_slide == main_rt.line_to_slide);
    CHECK(band_rt.layout.groups.size() == main_rt.layout.groups.size());
}

TEST_CASE("A Bible output shows the slides of the output it takes its breaks from",
          "[slides][bible][slide_breaks]")
{
    auto bible_box = [](std::string id, int width, int height) {
        OutputConfig oc;
        oc.id = id;
        oc.name = std::move(id);
        seventhslide::test::set_look(oc, {{"show_bible_text", true},
                                          {"bible_text_box_width", width},
                                          {"bible_text_box_height", height},
                                          {"bible_main_font_size", 40}});
        return oc;
    };
    SlideBuildInput in;
    in.kind = BuildKind::Bible;
    in.selection.kind = ContentKind::Bible;
    in.bible.chapter = 3;
    in.bible.verses = {
        {16, "For God so loved the world that He gave His only begotten Son, that whoever "
             "believes in Him should not perish but have everlasting life."},
        {17, "For God did not send His Son into the world to condemn the world."},
        {18, "He who believes in Him is not condemned."},
    };
    ApproxTextMeasurer measurer;
    const auto main = bible_box("main", 1600, 240);
    auto stage = bible_box("stage", 400, 60);

    in.outputs = {main};
    const auto alone = build_slides(in, measurer);
    in.outputs = {main, stage};
    const auto own = build_slides(in, measurer);
    show_slides_of(stage, "main");
    in.outputs = {stage, main};
    const auto led = build_slides(in, measurer);

    // Its own way, the small stage box cuts the verses finer, for everyone.
    REQUIRE(own.player.total_lines > alone.player.total_lines);
    const auto& stage_rt = led.outputs[0];
    const auto& main_rt = led.outputs[1];
    CHECK(led.player.all_lines == alone.player.all_lines);
    CHECK(main_rt.slide_texts == alone.outputs[0].slide_texts);
    CHECK(main_rt.line_to_slide == alone.outputs[0].line_to_slide);
    CHECK(stage_rt.follows_breaks(0));
    CHECK(stage_rt.slide_texts == main_rt.slide_texts);
    CHECK(stage_rt.line_to_slide == main_rt.line_to_slide);

    // With its own passage box hidden it still has the slides, for a design
    // that shows only what comes next.
    seventhslide::test::set_look(stage, {{"show_bible_text", false}});
    in.outputs = {stage, main};
    const auto hidden = build_slides(in, measurer);
    CHECK(hidden.outputs[0].follows_breaks(0));
    CHECK(hidden.outputs[0].slide_count() == main_rt.slide_count());
    CHECK(hidden.outputs[0].line_to_slide == main_rt.line_to_slide);
    CHECK_FALSE(hidden.outputs[0].bible_plan.verses.empty());

    // One that shows no passage gives no breaks: the stage cuts its own.
    seventhslide::test::set_look(stage, {{"show_bible_text", true}});
    auto blank_main = main;
    seventhslide::test::set_look(blank_main, {{"show_bible_text", false}});
    in.outputs = {stage, blank_main};
    const auto unled = build_slides(in, measurer);
    CHECK_FALSE(unled.outputs[0].follows_breaks(0));
    CHECK(unled.outputs[0].slide_count() > main_rt.slide_count());
}

TEST_CASE("A slide another output's breaks make too full shrinks to fit the box",
          "[slides][song][slide_breaks][scene]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "T";
    in.song.verse_order = "v1";
    in.song.lyrics = "---[Verse:1]---\nLine one\nLine two\nLine three\nLine four";
    auto stage = song_box("stage", 1800, 2);
    show_slides_of(stage, "main");
    in.outputs = {song_box("main", 1800, 4), stage};
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs[1].layout.groups.at(0).indices.size() == 4);

    auto frame_of = [&](const seventhslide::build::OutputRuntime& rt) {
        seventhslide::scene::SceneFrameRequest req{rt, SceneMode::Song, 1920, 1080, 0, {}};
        req.measurer = &measurer;
        return build_scene_frame(req);
    };
    auto height_of = [](const seventhslide::scene::SceneTextContent& text) {
        double h = 0.0;
        for (const auto& line : text.lines) {
            h += line.margin_top_px + line.metrics.value().height;
        }
        return h;
    };
    const auto main_frame = frame_of(built.outputs[0]);
    const auto stage_frame = frame_of(built.outputs[1]);
    REQUIRE(main_frame.text);
    REQUIRE(stage_frame.text);
    CHECK(main_frame.text->box.font_size == 48);
    CHECK(stage_frame.text->lines.size() == 4);
    CHECK(stage_frame.text->box.font_size < 48);
    CHECK(height_of(*stage_frame.text) <= stage_frame.text->box.height);

    // A slide that fits keeps its type.
    auto roomy = song_box("stage", 1800, 4);
    show_slides_of(roomy, "main");
    in.outputs = {song_box("main", 1800, 4), roomy};
    const auto fits = build_slides(in, measurer);
    const auto roomy_frame = frame_of(fits.outputs[1]);
    REQUIRE(roomy_frame.text);
    CHECK(roomy_frame.text->box.font_size == 48);

    // A passage's slide too, its verse numbers with it.
    auto bible_box = [](std::string id, int width, int height) {
        OutputConfig oc;
        oc.id = id;
        oc.name = std::move(id);
        seventhslide::test::set_look(oc, {{"show_bible_text", true},
                                          {"bible_text_box_width", width},
                                          {"bible_text_box_height", height},
                                          {"bible_main_font_size", 40}});
        return oc;
    };
    SlideBuildInput passage;
    passage.kind = BuildKind::Bible;
    passage.selection.kind = ContentKind::Bible;
    passage.bible.chapter = 3;
    passage.bible.verses = {{16, "For God so loved the world that He gave His only begotten "
                                 "Son, that whoever believes in Him should not perish."}};
    auto small = bible_box("stage", 600, 60);
    show_slides_of(small, "main");
    passage.outputs = {bible_box("main", 1600, 240), small};
    const auto verses = build_slides(passage, measurer);
    seventhslide::scene::SceneFrameRequest req{verses.outputs[1], SceneMode::Bible, 1920, 1080, 0, {}};
    req.measurer = &measurer;
    const auto bible_frame = build_scene_frame(req);
    REQUIRE(bible_frame.text);
    CHECK(bible_frame.text->box.font_size < 40);
    CHECK(height_of(*bible_frame.text) <= bible_frame.text->box.height);
}
