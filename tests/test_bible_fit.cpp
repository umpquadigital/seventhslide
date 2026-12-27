// Bible verse text must fit the box its theme defines.
//
// The fit pass (layout::bible_layout) and the paint pass (scene_builder ->
// text_painter) measure independently; when they disagree the painter clips the
// verse mid-glyph, because ``paint_text_content`` clips to the box rect. These
// tests pin the invariant end to end: every visual row the scene builder emits
// fits inside ``bible_text_box_*``.

#include <catch2/catch_test_macros.hpp>

#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/scene/scene_builder.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::layout::ITextMeasurer;
using seventhslide::model::OutputConfig;
using seventhslide::scene::SceneMode;
using seventhslide::scene::build_scene_frame;
using seventhslide::build::build_slides;
using seventhslide::model::ContentKind;
using seventhslide::test::input_for;

namespace {

constexpr const char* k_psalm23 =
    "The Lord is my shepherd; I shall not want. He maketh me to lie down in green "
    "pastures: he leadeth me beside the still waters. He restoreth my soul: he "
    "leadeth me in the paths of righteousness for his name's sake.";

/// Assert every bible slide of every output paints inside its own box.
void require_every_slide_fits(const seventhslide::build::SlideBuildResult& built,
                              ITextMeasurer& measurer)
{
    for (const auto& rt : built.outputs) {
        for (int i = 0; i < static_cast<int>(rt.slide_texts.size()); ++i) {
            const auto frame = build_scene_frame({.runtime = rt,
                                                  .mode = SceneMode::Bible,
                                                  .slide_index = i,
                                                  .measurer = &measurer});
            REQUIRE(frame.text.has_value());
            const auto& text = *frame.text;
            const double lh = std::ceil(text.box.font_size * text.box.line_height);
            INFO("output=" << rt.name << " slide=" << i << " rows=" << text.lines.size()
                 << " size=" << text.box.font_size << " box=" << text.box.width << "x"
                 << text.box.height);
            CHECK(static_cast<double>(text.lines.size()) * lh <= text.box.height);
            // A row with a citation larger than the text paints taller.
            double painted = 0.0;
            for (const auto& line : text.lines) {
                REQUIRE(line.metrics.has_value());
                painted += line.metrics->height;
                CHECK(line.metrics->width <= text.box.width + 0.5);
            }
            CHECK(painted <= text.box.height);
        }
    }
}

/// A look of 40 px verses in a box ``width`` by ``height``, with ``extra``.
[[nodiscard]] json passage_look(int width, int height, const json& extra = json::object())
{
    json look = {{"font_family", "Helvetica"},
                 {"show_bible_text", true},
                 {"bible_main_font_size", 40},
                 {"bible_main_font_family", "Helvetica"},
                 {"bible_text_box_width", width},
                 {"bible_text_box_height", height}};
    look.update(extra);
    return look;
}

/// An output called ``name`` with ``look``.
[[nodiscard]] OutputConfig output_with(const json& look, const char* name = "Main")
{
    OutputConfig oc{.name = name};
    seventhslide::test::set_look(oc, look);
    return oc;
}

[[nodiscard]] json numbers_at(int size)
{
    return {{"show_bible_verse_numbers", true},
            {"bible_verse_font_size", size},
            {"bible_verse_margin_right_pct", 60}};
}

[[nodiscard]] seventhslide::build::SlideBuildResult build_psalm(
    const std::vector<OutputConfig>& outputs, ITextMeasurer& measurer)
{
    auto in = input_for(ContentKind::Bible, outputs);
    in.bible.chapter = 23;
    in.bible.verses = {{1, k_psalm23}};
    return build_slides(in, measurer);
}

}  // namespace

TEST_CASE("bible chunks fit every output, not just the one with fewest lines", "[layout][bible][fit]")
{
    // Chunks are shared across outputs, so they must satisfy the tightest box in
    // every dimension. Main is short but wide; Foldback is tall but narrow, so it
    // wins on line count while losing badly on width.
    const OutputConfig main = output_with(passage_look(1600, 200));

    OutputConfig foldback = main;
    foldback.name = "Foldback";
    seventhslide::test::set_look(foldback, {{"bible_text_box_width", 420},
                                            {"bible_text_box_height", 400}});

    ApproxTextMeasurer measurer;
    require_every_slide_fits(build_psalm({main, foldback}, measurer), measurer);
}

TEST_CASE("bible verse fits when the theme's citation font is larger than the body", "[layout][bible][fit]")
{
    // Paint draws the leading ``ch:v`` as its own span plus a right margin. When
    // that is wider than the plain prefix the fit pass measured, the first row
    // needs the extra width budgeted or it runs past the box edge.
    ApproxTextMeasurer measurer;
    require_every_slide_fits(
        build_psalm({output_with(passage_look(700, 300, numbers_at(80)))}, measurer), measurer);
}

TEST_CASE("bible verse wraps after the citation instead of fusing it to the first word", "[layout][bible][fit]")
{
    // Layout's marker is ``"23:1 "``. Fusing to ``"23:1The"`` made that first
    // token wider than a tight box, so paint clipped it mid-glyph.
    ApproxTextMeasurer measurer;
    const auto built =
        build_psalm({output_with(passage_look(270, 400, numbers_at(80)))}, measurer);
    REQUIRE_FALSE(built.outputs[0].slide_texts.empty());
    REQUIRE(built.outputs[0].slide_texts[0].find("23:1 ") == 0);
    require_every_slide_fits(built, measurer);
}

TEST_CASE("A word wider than the passage box is cut to fit it, and its rows are counted",
          "[layout][bible][fit]")
{
    const struct {
        int height;
        const char* verse;
    } cases[] = {
        {400, "And they called his name Mahershalalhashbaz in that day."},
        // The name alone takes all four rows the box holds, so the words around
        // it cannot share its slide.
        {200, "They called his name Mahershalalhashbazmahershalalhashbaz in that day."},
    };
    for (const auto& [height, verse] : cases) {
        INFO("a box 200 by " << height);
        auto in = input_for(ContentKind::Bible, {output_with(passage_look(200, height))});
        in.bible.chapter = 8;
        in.bible.verses = {{3, verse}};
        ApproxTextMeasurer measurer;
        require_every_slide_fits(build_slides(in, measurer), measurer);
    }
}

TEST_CASE("A verse number cut off alone stays off a screen without verse numbers",
          "[layout][bible][fit]")
{
    // A huge number cannot share a row with a word, and the box holds one row.
    const OutputConfig numbered = output_with(passage_look(300, 100, numbers_at(80)), "Numbered");
    OutputConfig plain = numbered;
    plain.name = "Plain";
    seventhslide::test::set_look(plain, {{"show_bible_text", true},
                                         {"show_bible_verse_numbers", false}});
    auto in = input_for(ContentKind::Bible, {numbered, plain});
    in.bible.chapter = 3;
    in.bible.verses = {{16, "Understanding comes."}, {17, "Understanding stays."}};
    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    REQUIRE(std::ranges::find(built.player.all_lines, "3:16") != built.player.all_lines.end());

    const auto& rt = built.outputs[1];
    CHECK(rt.line_to_slide == std::vector<int>{0, 0, 0, 1, 1, 1});
    for (const auto& text : rt.slide_texts) {
        INFO(text);
        CHECK(text.find("3:") == std::string::npos);
        CHECK_FALSE(text.empty());
    }
}

TEST_CASE("A verse number wider than its box stays whole and looks like one",
          "[layout][bible][fit]")
{
    auto in = input_for(ContentKind::Bible, {output_with(passage_look(200, 800, numbers_at(120)))});
    in.bible.chapter = 3;
    in.bible.verses = {{16, "For God so loved."}};
    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    const auto frame = build_scene_frame({.runtime = built.outputs[0],
                                          .mode = SceneMode::Bible,
                                          .slide_index = 0,
                                          .measurer = &measurer});
    REQUIRE(frame.text.has_value());
    REQUIRE_FALSE(frame.text->lines.empty());
    const auto& first = frame.text->lines.front().runs.front();
    CHECK(first.text == "3:16");
    CHECK(first.style.size_pct == 300);
}
