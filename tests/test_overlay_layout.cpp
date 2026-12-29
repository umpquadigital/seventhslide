// Overlay boxes and text lines are wrapped and measured once, when a frame is
// built, with the layout engine lyrics use.

#include <catch2/catch_test_macros.hpp>

#include "font_fixtures.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/fonts/font_registry.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/layout/scroll.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/scene/text_metrics.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::layout::FontStyle;
using seventhslide::layout::StyledWords;
using seventhslide::layout::OverlayBox;
using seventhslide::layout::OverlayLayout;
using seventhslide::layout::bind_run_measurer;
using seventhslide::layout::lay_out_overlay;
using seventhslide::model::parse_inline_markup;
using seventhslide::scene::SceneTextBoxStyle;
using seventhslide::scene::SceneTextLine;

namespace {

/// A 40 px box: the approx measurer makes every character 20 px wide.
OverlayBox box_of(std::vector<const char*> lines, double width)
{
    OverlayBox box{{0, 0, width, 1000}, {.font_family = "Sans", .font_size = 40}};
    for (const char* line : lines) {
        box.lines.push_back(parse_inline_markup(line));
    }
    return box;
}

std::string row_text(const seventhslide::layout::OverlayRow& row)
{
    std::string out;
    for (const auto& run : row.runs) {
        out += run.text;
    }
    return out;
}

std::vector<std::string> row_texts(const OverlayLayout& layout)
{
    std::vector<std::string> out;
    for (const auto& row : layout.rows) {
        out.push_back(row_text(row));
    }
    return out;
}

FontStyle box_font()
{
    return {.family = "Sans", .size_px = 40};
}

}  // namespace

TEST_CASE("An overlay line breaks where a lyric line of the same text breaks", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    const char* text = "A mighty fortress is our God, a bulwark never failing";
    for (const int width : {200, 333, 500, 900}) {
        INFO("width " << width);
        const auto lyric = seventhslide::layout::wrap_marked_text_to_width(
            text, bind_run_measurer(measurer, box_font()), width);
        REQUIRE(row_texts(lay_out_overlay(box_of({text}, width), measurer)) == lyric);
    }
}

TEST_CASE("Whitespace inside an overlay line is kept, and not at its ends or a break", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    REQUIRE(row_texts(lay_out_overlay(box_of({"Name:   Value"}, 1000), measurer))
            == std::vector<std::string>{"Name:   Value"});
    REQUIRE(row_texts(lay_out_overlay(box_of({"   lead"}, 1000), measurer))
            == std::vector<std::string>{"lead"});
    REQUIRE(row_texts(lay_out_overlay(box_of({"trail   "}, 1000), measurer))
            == std::vector<std::string>{"trail"});

    // "aaaa bbbb" in room for one word: the space at the break is in neither
    // row, so it never counts toward where a centred row sits.
    const auto wrapped = lay_out_overlay(box_of({"aaaa bbbb"}, 100), measurer);
    REQUIRE(row_texts(wrapped) == std::vector<std::string>{"aaaa", "bbbb"});
    REQUIRE(wrapped.rows[0].width == 80.0);
    REQUIRE(wrapped.rows[1].width == 80.0);
}

TEST_CASE("A styled word is not split where its style changes", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    // Room for "Bulwark" (140 px) but not "Bulwark never".
    const auto layout = lay_out_overlay(box_of({"Bul<b>wark</b> never"}, 150), measurer);
    REQUIRE(row_texts(layout) == std::vector<std::string>{"Bulwark", "never"});
    REQUIRE(layout.rows[0].runs.size() == 2);
    REQUIRE(layout.rows[0].runs[1].style.bold);
    REQUIRE(layout.rows[0].runs[1].x == 60.0);
}

TEST_CASE("A word wider than the box is broken between characters", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    // Nine two-byte characters, 180 px, in a 160 px box.
    const std::string word = "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
    const auto layout = lay_out_overlay(box_of({(word + " ok").c_str()}, 160), measurer);
    // Eight whole characters fit a row; the last piece shares its row with the
    // next word.
    REQUIRE(row_texts(layout)
            == std::vector<std::string>{word.substr(0, 16), word.substr(16) + " ok"});

    // A word that fits is left whole.
    const auto words = StyledWords::spans(parse_inline_markup("fits fine"));
    REQUIRE(words.cut(bind_run_measurer(measurer, box_font()), 100, {0, words.size()}).size() == 2);
}

TEST_CASE("Overlay rows stack with line gaps, and runs sit centred in their row", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    auto box = box_of({"one", "", "x<rise=50>2</rise>"}, 1000);
    box.line_height = 1.5;
    box.line_gap = 50;
    const auto layout = lay_out_overlay(box, measurer);

    // 40 px at 1.5 is a 60 px row; logical lines are 20 px (50%) apart, and an
    // empty line keeps its row.
    REQUIRE(layout.rows.size() == 3);
    REQUIRE(layout.rows[0].y == 0.0);
    REQUIRE(layout.rows[1].y == 80.0);
    REQUIRE(layout.rows[1].runs.empty());
    REQUIRE(layout.rows[2].y == 160.0);
    REQUIRE(layout.height == 220.0);
    for (const auto& row : layout.rows) {
        REQUIRE(row.height == 60.0);
    }
    // Approx metrics: ascent 32, height 40, so the baseline is 10 + 32.
    REQUIRE(layout.rows[0].runs[0].baseline == 42.0);
    // Rise is a share of the box size: 50% of 40 lifts the "2" by 20.
    REQUIRE(layout.rows[2].runs.size() == 2);
    REQUIRE(layout.rows[2].runs[1].baseline == 22.0);
    REQUIRE(layout.rows[2].runs[1].x == 20.0);
}

TEST_CASE("An indicator's label gap is that many spaces and never grows the row", "[layout][overlay][indicator]")
{
    using seventhslide::scene::IndicatorItem;
    using seventhslide::scene::indicator_line;
    ApproxTextMeasurer measurer;
    const std::vector<IndicatorItem> items{{"V1", true}, {"C1", false}, {"B1", false}};
    // Approx measurer: a 40 px space is 20 px, a label 40 px.
    const auto lay_out = [&](double gap, int width) {
        auto box = box_of({}, width);
        box.lines.push_back(indicator_line(items, gap));
        return lay_out_overlay(box, measurer);
    };
    const auto row_height = lay_out(1.0, 1000).rows.at(0).height;
    for (const double gap : {0.1, 0.5, 1.0, 2.5, 4.0}) {
        const auto layout = lay_out(gap, 1000);
        REQUIRE(layout.rows.size() == 1);
        const auto& row = layout.rows[0];
        CHECK(row.height == row_height);
        CHECK(std::abs(row.width - (3 * 40 + 2 * gap * 20)) < 1e-9);
    }
    // The gap is whitespace, so a narrow box still wraps between labels.
    CHECK(row_texts(lay_out(0.5, 60)) == std::vector<std::string>{"V1", "C1", "B1"});
    CHECK(row_texts(lay_out(2.0, 60)) == std::vector<std::string>{"V1", "C1", "B1"});
}

TEST_CASE("Paragraph spaces go between paragraphs, on top of the line gap",
          "[layout][overlay][paragraph]")
{
    ApproxTextMeasurer measurer;
    OverlayBox box = box_of({"one", "two", "three"}, 400);
    box.paragraph.space_before = 10;
    box.paragraph.space_after = 5;
    const auto laid = lay_out_overlay(box, measurer);
    REQUIRE(laid.rows.size() == 3);
    CHECK(laid.rows[0].y == 0.0);
    CHECK(laid.rows[1].y == laid.rows[0].height + 15.0);
    CHECK(laid.rows[2].y == laid.rows[1].y + laid.rows[1].height + 15.0);
    CHECK(laid.height == laid.rows[2].y + laid.rows[2].height);
    CHECK(laid.font_scale == 1.0);
}

TEST_CASE("Bullets mark each paragraph and hang its rows after the mark",
          "[layout][overlay][paragraph][bullets]")
{
    ApproxTextMeasurer measurer;
    // 20 px a character: "aa bb cc" wraps in a 160 px box once the mark hangs.
    OverlayBox box = box_of({"aa bb cc", "dd"}, 160);
    box.paragraph.bullets = seventhslide::canvas::Bullets::Disc;
    const auto laid = lay_out_overlay(box, measurer);
    REQUIRE(laid.rows.size() >= 3);
    REQUIRE_FALSE(laid.rows[0].runs.empty());
    CHECK(laid.rows[0].runs[0].text == "\u2022");
    CHECK(laid.rows[0].runs[0].x == 0.0);
    const double hang = laid.rows[0].runs[1].x;
    CHECK(hang > 20.0);
    // The paragraph's next row starts where the words did, not at the mark.
    CHECK(laid.rows[1].runs[0].x == hang);
    CHECK(laid.rows[1].runs[0].text != "\u2022");
    // Numbers count the paragraphs that get one: a blank line has none.
    box.paragraph.bullets = seventhslide::canvas::Bullets::Number;
    const auto numbered = lay_out_overlay(box, measurer);
    CHECK(numbered.rows[0].runs[0].text == "1.");
    CHECK(numbered.rows.back().runs[0].text == "2.");
    CHECK(numbered.rows.back().runs[1].text == "dd");
    OverlayBox gappy = box_of({"aa", "", "bb"}, 400);
    gappy.paragraph.bullets = seventhslide::canvas::Bullets::Number;
    const auto counted = lay_out_overlay(gappy, measurer);
    REQUIRE(counted.rows.size() == 3);
    CHECK(counted.rows[0].runs[0].text == "1.");
    CHECK(counted.rows[1].runs.empty());
    CHECK(counted.rows[2].runs[0].text == "2.");
}

TEST_CASE("A chord line keeps the margins but takes no bullet", "[layout][overlay][paragraph][chords]")
{
    ApproxTextMeasurer measurer;
    OverlayBox box = box_of({"[G]aa bb [C]cc dd"}, 200);
    box.show_chords = true;
    box.paragraph.margins.left = 40;
    box.paragraph.margins.right = 40;
    box.paragraph.bullets = seventhslide::canvas::Bullets::Disc;
    const auto laid = lay_out_overlay(box, measurer);
    REQUIRE_FALSE(laid.rows.empty());
    for (const auto& row : laid.rows) {
        CHECK(row.width <= 120.0 + 1e-6);
        for (const auto& run : row.runs) {
            CHECK(run.text != "\u2022");
        }
    }
}

TEST_CASE("An indent moves a paragraph's first row only, and margins narrow every row",
          "[layout][overlay][paragraph]")
{
    ApproxTextMeasurer measurer;
    OverlayBox box = box_of({"aa bb cc dd"}, 200);
    box.paragraph.indent = 60;
    const auto indented = lay_out_overlay(box, measurer);
    REQUIRE(indented.rows.size() >= 2);
    CHECK(indented.rows[0].runs[0].x == 60.0);
    CHECK(indented.rows[1].runs[0].x == 0.0);
    // The first row has 140 px: "aa bb cc" is 160, so it takes two words.
    CHECK(row_text(indented.rows[0]) == "aa bb");

    OverlayBox wide = box_of({"aa bb cc dd"}, 200);
    wide.paragraph.margins.left = 40;
    wide.paragraph.margins.right = 40;
    const auto inset = lay_out_overlay(wide, measurer);
    const auto narrow = lay_out_overlay(box_of({"aa bb cc dd"}, 120), measurer);
    CHECK(row_texts(inset) == row_texts(narrow));
}

TEST_CASE("Shrink to fit scales the type down until the rows fit the box",
          "[layout][overlay][paragraph][fit]")
{
    ApproxTextMeasurer measurer;
    OverlayBox box = box_of({"aa bb cc dd ee ff gg hh"}, 200);
    box.h = 120;
    const auto overflowing = lay_out_overlay(box, measurer);
    CHECK(overflowing.height > box.h);
    CHECK(overflowing.font_scale == 1.0);

    box.paragraph.shrink_to_fit = true;
    box.paragraph.margins.top = 10;
    const auto fitted = lay_out_overlay(box, measurer);
    CHECK(fitted.font_scale < 1.0);
    CHECK(fitted.height <= box.h - 10);
    CHECK(fitted.rows.size() < overflowing.rows.size());
    // The type never goes below 8 px: a box too small for that stays overfull.
    box.h = 4;
    const auto tiny = lay_out_overlay(box, measurer);
    CHECK(tiny.font_scale * box.font_size >= 8.0);
}

TEST_CASE("Shrink to fit takes the step the 5% steps tried in turn would",
          "[layout][overlay][paragraph][fit]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::fonts::FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    seventhslide::layout::QtTextMeasurer qt_measurer(fonts);
    ApproxTextMeasurer approx_measurer;

    // Each step tried in turn, 5% smaller each time and rounded, until the
    // rows fit or the type is 8 px or under.
    const auto stepwise = [](OverlayBox box, seventhslide::layout::ITextMeasurer& measurer) {
        box.paragraph.shrink_to_fit = false;
        OverlayLayout out = lay_out_overlay(box, measurer);
        const double avail_h = box.h - box.paragraph.margins.top - box.paragraph.margins.bottom;
        double scale = 1.0;
        int size = box.font_size;
        while (!out.rows.empty() && out.height > avail_h && size > 8) {
            scale *= 0.95;
            OverlayBox smaller = box;
            smaller.font_size = std::max(1, static_cast<int>(std::lround(box.font_size * scale)));
            if (smaller.font_size == size) {
                continue;
            }
            size = smaller.font_size;
            smaller.letter_spacing = box.letter_spacing * scale;
            for (auto& line : smaller.lines) {
                for (auto& span : line) {
                    if (span.style.size_px > 0.0) {
                        span.style.size_px *= scale;
                    }
                }
            }
            out = lay_out_overlay(smaller, measurer);
            out.font_scale = static_cast<double>(size) / box.font_size;
        }
        return out;
    };

    const std::vector<std::vector<const char*>> texts{
        {"Amazing grace how sweet the sound"},
        {"Amazing grace how sweet the sound", "That saved a wretch like me",
         "I once was lost but now am found", "Was blind but now I see"},
        {"<size=150>Big</size> and small words <b>bold</b> mixed in a line that wraps",
         "", "after a blank line"},
        {"Averyveryverylongwordthatwillnotwrapanywhere at all"},
    };
    int compared = 0;
    int shrunk = 0;
    for (auto* measurer : std::vector<seventhslide::layout::ITextMeasurer*>{&approx_measurer,
                                                                           &qt_measurer}) {
        for (const auto& text : texts) {
            for (const int width : {150, 320, 700, 1600}) {
                for (const int height : {20, 60, 130, 260, 500, 900}) {
                    for (const int font_size : {9, 30, 48, 120, 300}) {
                        for (const double tracking : {0.0, 3.0}) {
                            OverlayBox box = box_of(text, width);
                            box.font_family = std::string(seventhslide::test::k_fixture_sans);
                            box.h = height;
                            box.font_size = font_size;
                            box.letter_spacing = tracking;
                            box.paragraph.margins.top = 5;
                            box.paragraph.shrink_to_fit = true;
                            const auto want = stepwise(box, *measurer);
                            const auto got = lay_out_overlay(box, *measurer);
                            INFO("width " << width << " height " << height << " size "
                                          << font_size << " tracking " << tracking);
                            CHECK(got.font_scale == want.font_scale);
                            CHECK(got == want);
                            ++compared;
                            shrunk += want.font_scale < 1.0 ? 1 : 0;
                        }
                    }
                }
            }
        }
    }
    // Most of them shrink, some as far as they go.
    CHECK(shrunk > compared / 2);
}

namespace {

// Measures as ApproxTextMeasurer does, keeping each type size it was asked
// about: one per size the box was laid out at.
class SizeCountingMeasurer final : public seventhslide::layout::ITextMeasurer {
public:
    [[nodiscard]] double measure_width(std::string_view text, const FontStyle& style) override
    {
        sizes.insert(style.size_px);
        return inner_.measure_width(text, style);
    }
    [[nodiscard]] seventhslide::layout::FontMetrics font_metrics(const FontStyle& style) override
    {
        sizes.insert(style.size_px);
        return inner_.font_metrics(style);
    }

    std::set<double> sizes;

private:
    ApproxTextMeasurer inner_;
};

}  // namespace

TEST_CASE("Shrink to fit lays a box a step or two too full out once or twice more",
          "[layout][overlay][paragraph][fit]")
{
    ApproxTextMeasurer approx;
    OverlayBox box = box_of({"aa bb cc dd ee ff gg hh ii jj kk ll"}, 300);
    box.font_size = 48;
    const auto height_at = [&](int size) {
        OverlayBox at = box;
        at.font_size = size;
        return lay_out_overlay(at, approx).height;
    };
    // The first two steps down from 48 px.
    const int step0 = static_cast<int>(std::lround(48 * 0.95));
    const int step1 = static_cast<int>(std::lround(48 * 0.95 * 0.95));
    REQUIRE(height_at(48) > height_at(step0));
    REQUIRE(height_at(step0) > height_at(step1));
    box.paragraph.shrink_to_fit = true;

    for (const auto& [size, layouts] : {std::pair{step0, 2U}, std::pair{step1, 3U}}) {
        box.h = height_at(size);
        SizeCountingMeasurer counting;
        const auto fitted = lay_out_overlay(box, counting);
        INFO("fits at " << size << " px");
        CHECK(fitted.font_scale == static_cast<double>(size) / 48);
        CHECK(counting.sizes.size() == layouts);
    }
}

TEST_CASE("Grow to fit takes the largest size that fits and cuts no word",
          "[layout][overlay][paragraph][fit]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::fonts::FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    seventhslide::layout::QtTextMeasurer qt_measurer(fonts);
    ApproxTextMeasurer approx_measurer;

    const std::vector<std::vector<const char*>> texts{
        {"Amazing grace how sweet the sound"},
        {"Amazing grace how sweet the sound", "That saved a wretch like me"},
        {"<size=150>Big</size> and small words", "", "after a blank line"},
        {"Hallelujah"},
    };
    int grown = 0;
    for (auto* measurer : std::vector<seventhslide::layout::ITextMeasurer*>{&approx_measurer,
                                                                           &qt_measurer}) {
        for (const auto& text : texts) {
            for (const int width : {320, 700, 1600}) {
                for (const int height : {60, 260, 900}) {
                    for (const int columns : {1, 2}) {
                        OverlayBox box = box_of(text, width);
                        box.font_family = std::string(seventhslide::test::k_fixture_sans);
                        box.h = height;
                        box.font_size = 20;
                        box.letter_spacing = 1.0;
                        box.paragraph.margins.top = 5;
                        box.paragraph.columns = columns;
                        const double avail_h = height - 5;
                        const auto own = lay_out_overlay(box, *measurer);
                        box.paragraph.grow_to_fit = true;
                        const auto got = lay_out_overlay(box, *measurer);
                        INFO("width " << width << " height " << height << " columns " << columns
                                      << " text " << text.front());
                        if (own.height > avail_h) {
                            CHECK(got == own);  // too big already: growing never shrinks
                            continue;
                        }
                        CHECK(got.height <= avail_h);
                        const int size = static_cast<int>(std::lround(20 * got.font_scale));
                        grown += size > 20 ? 1 : 0;

                        // One pixel more is too high, or wider than a word's row.
                        OverlayBox next = box;
                        next.paragraph.grow_to_fit = false;
                        next.font_size = size + 1;
                        next.letter_spacing = 1.0 * next.font_size / 20;
                        const FontStyle style{.family = next.font_family,
                                              .size_px = static_cast<double>(next.font_size),
                                              .letter_spacing = next.letter_spacing};
                        const auto measure = bind_run_measurer(*measurer, style);
                        bool cuts = false;
                        for (const auto& line : next.lines) {
                            cuts = cuts
                                || StyledWords::spans(line).cuts_a_word(
                                    measure, seventhslide::layout::overlay_column_width(next),
                                    {0, StyledWords::spans(line).size()});
                        }
                        // A font taller than its line box reaches below the last row.
                        const auto metrics = measurer->font_metrics(style);
                        const double below = std::max(
                            0.0, metrics.ascent + metrics.descent - next.font_size * 1.15);
                        CHECK((cuts
                               || lay_out_overlay(next, *measurer).height + 2 * below + 2 > avail_h));
                    }
                }
            }
        }
    }
    CHECK(grown > 80);
}

TEST_CASE("Type grown to fit keeps its descenders in the box", "[layout][overlay][paragraph][fit]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    for (const char* family : {"Oswald", "Open Sans", "Liberation Sans"}) {
        for (const double line_height : {1.0, 1.15}) {
            for (const double margin : {0.0, 30.0}) {
                OverlayBox box = box_of({"Glory"}, 3000);
                box.font_family = family;
                box.h = 400;
                box.line_height = line_height;
                box.paragraph.margins.bottom = margin;
                box.paragraph.grow_to_fit = true;
                const auto laid = lay_out_overlay(box, measurer);
                INFO(family << " line height " << line_height << " margin " << margin);
                REQUIRE(laid.rows.size() == 1);
                CHECK(laid.font_scale > 5.0);

                // As a box at the bottom paints it.
                const FontStyle style{.family = family, .size_px = box.font_size * laid.font_scale};
                const double top = box.h - margin - laid.height;
                const double baseline = top + laid.rows[0].runs.at(0).baseline;
                CHECK(top >= 0.0);
                CHECK(baseline + measurer.font_metrics(style).descent <= box.h + 0.01);
            }
        }
    }
}

TEST_CASE("Growing to fit leaves room below the last row for its own type alone",
          "[layout][overlay][paragraph][fit]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    OverlayBox box = box_of({"<size=300>A</size>", "Glory"}, 3000);
    box.font_family = "Oswald";
    box.h = 400;
    box.line_height = 1.0;
    box.paragraph.grow_to_fit = true;
    const auto laid = lay_out_overlay(box, measurer);
    REQUIRE(laid.rows.size() == 2);
    const auto& last = laid.rows[1];
    CHECK(laid.rows[0].overhang > 2 * last.overhang);
    const double reach = last.y + last.height + last.overhang;
    CHECK(reach <= box.h);
    // A pixel more is up to four of rows and one of what is below them.
    CHECK(reach > box.h - 6);
}

TEST_CASE("Grow and shrink to fit are apart", "[layout][overlay][paragraph][fit]")
{
    ApproxTextMeasurer measurer;
    OverlayBox small = box_of({"aa bb"}, 800);
    OverlayBox big = box_of({"aa bb cc dd ee ff gg hh"}, 200);
    big.h = 120;
    const auto scale = [&](OverlayBox box, bool shrink, bool grow) {
        box.paragraph.shrink_to_fit = shrink;
        box.paragraph.grow_to_fit = grow;
        return lay_out_overlay(box, measurer).font_scale;
    };
    CHECK(scale(small, false, false) == 1.0);
    CHECK(scale(small, true, false) == 1.0);
    CHECK(scale(small, false, true) > 1.0);
    CHECK(scale(small, true, true) == scale(small, false, true));
    CHECK(scale(big, false, false) == 1.0);
    CHECK(scale(big, false, true) == 1.0);
    CHECK(scale(big, true, false) < 1.0);
    CHECK(scale(big, true, true) == scale(big, true, false));
}

TEST_CASE("Growing to fit stops at a word's width, not at a row of unspaced script",
          "[layout][overlay][paragraph][fit]")
{
    ApproxTextMeasurer measurer;
    // Ten characters of 20 px at 40 px: 200 px of a 300 px box.
    OverlayBox word = box_of({"Hallelujah"}, 300);
    word.paragraph.grow_to_fit = true;
    CHECK(lay_out_overlay(word, measurer).rows.size() == 1);
    CHECK(lay_out_overlay(word, measurer).font_scale == 1.5);

    // A word its own size cuts already is not made worse.
    word.w = 100;
    CHECK(lay_out_overlay(word, measurer).font_scale == 1.0);

    // A chord line's word goes across rows only between its cells.
    OverlayBox chords = box_of({"[G]Halle[C]lujah"}, 300);
    chords.show_chords = true;
    chords.paragraph.grow_to_fit = true;
    const auto sung = lay_out_overlay(chords, measurer);
    CHECK(sung.rows.size() == 1);
    CHECK(sung.font_scale > 1.0);

    // Chinese has no spaces to break at: it wraps to fill the box.
    OverlayBox unspaced = box_of({"奇異恩典何等甘甜"}, 300);
    unspaced.paragraph.grow_to_fit = true;
    CHECK(lay_out_overlay(unspaced, measurer).rows.size() > 1);
}

TEST_CASE("Growing to fit tries few sizes", "[layout][overlay][paragraph][fit]")
{
    OverlayBox box = box_of({"aa bb cc dd ee ff gg hh"}, 1600);
    box.h = 400;
    box.paragraph.grow_to_fit = true;
    SizeCountingMeasurer counting;
    CHECK(lay_out_overlay(box, counting).font_scale > 1.0);
    CHECK(counting.sizes.size() <= 12);
}

TEST_CASE("A box with no lines or no area lays out to nothing", "[layout][overlay]")
{
    ApproxTextMeasurer measurer;
    REQUIRE(lay_out_overlay(box_of({}, 500), measurer).rows.empty());
    REQUIRE(lay_out_overlay(box_of({"text"}, 0), measurer).rows.empty());
}

TEST_CASE("A text line's metrics place each run where the one before it ends", "[scene][metrics]")
{
    ApproxTextMeasurer measurer;
    const SceneTextBoxStyle box{.font_size = 40, .line_height = 1.5};
    SceneTextLine line;
    seventhslide::model::TextStyle number{.size_pct = 50, .margin_right_pct = 50};
    line.runs = {{"16", number}, {"For God", {}}};

    const auto m = seventhslide::scene::measure_text_line(line, box, {}, measurer);
    // "16" at 20 px is 2 x 10 px, plus a margin of half of 20 px.
    REQUIRE(m.x == std::vector<double>{0.0, 30.0});
    REQUIRE(m.width == 30.0 + 7 * 20.0);
    REQUIRE(m.height == 60.0);
    REQUIRE(m.baseline == 10.0 + 32.0);

    // The active line's own size drives its box.
    line.type.size = 80;
    REQUIRE(seventhslide::scene::measure_text_line(line, box, {}, measurer).height == 120.0);
}

TEST_CASE("A chord line's metrics place each cell and both baselines", "[scene][metrics]")
{
    // The approx measurer's fonts: ascent 0.8, descent 0.2, capitals 0.7 of the size.
    ApproxTextMeasurer measurer;
    const SceneTextBoxStyle box{.font_size = 40, .line_height = 1.2};
    const SceneTextLine line{.chords = seventhslide::layout::parse_chord_line("[G]Amazing [D/F#]it")};
    const seventhslide::layout::ChordStyle chords;

    const auto m = seventhslide::scene::measure_text_line(line, box, chords, measurer);
    REQUIRE(m.x.size() == line.chords.items.size());
    REQUIRE(m.x.front() == 0.0);
    for (std::size_t i = 1; i < m.x.size(); ++i) {
        REQUIRE(m.x[i] > m.x[i - 1]);
    }
    // The lyric's own 48 px line box (4 px leading each side) opened up for a
    // 27 px chord row: 30 px chords' 21 px capitals and a 6 px (15%) gap.
    // Above the chords: the leading and the 4 px the lyric font leaves above
    // its capitals.
    REQUIRE(m.height == 48.0 + 27.0);
    REQUIRE(m.chord_baseline == 4.0 + 4.0 + 21.0);
    REQUIRE(m.baseline == 4.0 + 27.0 + 32.0);
}

TEST_CASE("Line spacing goes between chord lines, not between a chord and its words",
          "[scene][metrics][chords]")
{
    ApproxTextMeasurer measurer;
    SceneTextBoxStyle box;
    box.font_size = 40;
    const SceneTextLine line{.chords = seventhslide::layout::parse_chord_line("[G]Amazing grace")};
    // From the chord baseline to the top of the lyric's capitals.
    auto chord_to_lyric = [](const seventhslide::scene::SceneLineMetrics& m) {
        return m.baseline - 28.0 - m.chord_baseline;
    };

    box.line_height = 1.2;
    const auto tight = seventhslide::scene::measure_text_line(line, box, {}, measurer);
    box.line_height = 2.0;
    const auto loose = seventhslide::scene::measure_text_line(line, box, {}, measurer);
    REQUIRE(loose.height == tight.height + 32.0);
    REQUIRE(chord_to_lyric(loose) == chord_to_lyric(tight));
    REQUIRE(chord_to_lyric(tight) == 6.0);

    // Full-size chords with no gap sit right on the lyric's capitals.
    box.line_height = 1.2;
    const auto big = seventhslide::scene::measure_text_line(
        line, box, {.size_pct = 100, .gap_pct = 0, .color = "#ffffff"}, measurer);
    REQUIRE(big.height == 48.0 + 28.0);
    REQUIRE(chord_to_lyric(big) == 0.0);
}

// The approx measurer gives a 40 px lyric 20 px a character and its 30 px
// chords 15 px, so a chord font space (the gap between chords) is 15 px.
TEST_CASE("Chords on a line never run into one another", "[scene][metrics][chords]")
{
    ApproxTextMeasurer measurer;
    SceneTextBoxStyle box;
    box.font_size = 40;
    auto measure = [&](std::string_view markup) {
        const SceneTextLine line{.chords = seventhslide::layout::parse_chord_line(markup)};
        return seventhslide::scene::measure_text_line(line, box, {}, measurer);
    };

    SECTION("chords with room keep their syllables' places")
    {
        const auto m = measure("[G]Amazing [D]grace");
        REQUIRE(m.x == std::vector<double>{0.0, 140.0, 160.0});
        REQUIRE(m.width == 260.0);
    }

    SECTION("a chord with no syllable takes its own width")
    {
        // Am7 is 45 px: D waits for it and the gap.
        const auto m = measure("[Am7][D]Lord");
        REQUIRE(m.x == std::vector<double>{0.0, 60.0});
        REQUIRE(m.width == 140.0);
        REQUIRE(m.hyphens.empty());
    }

    SECTION("a line of chords alone spaces them out")
    {
        const auto m = measure("[G] [Em7] [D]");
        REQUIRE(m.x == std::vector<double>{0.0, 0.0, 30.0, 30.0, 90.0});
        REQUIRE(m.width == 105.0);
        REQUIRE(m.hyphens.empty());
    }

    SECTION("a chord wider than its syllable pushes the next one along")
    {
        // Gsus4 (75 px) over "i" (20 px): "n" and its G move to 90, and a
        // hyphen (20 px) sits in the middle of the 70 px the word opened.
        const auto m = measure("[Gsus4]i[G]n");
        REQUIRE(m.x == std::vector<double>{0.0, 90.0});
        REQUIRE(m.width == 110.0);
        REQUIRE(m.hyphens == std::vector<double>{45.0});
    }

    SECTION("a word opened less than a space gets no hyphen")
    {
        // Am (30 px) is free at 45; "ii" ends at 40.
        const auto m = measure("[Am]ii[G]n");
        REQUIRE(m.x == std::vector<double>{0.0, 45.0});
        REQUIRE(m.hyphens.empty());
    }

    SECTION("a last chord past the lyric counts in the width")
    {
        const auto m = measure("end[Gsus4]");
        REQUIRE(m.x == std::vector<double>{0.0, 60.0});
        REQUIRE(m.width == 135.0);
    }
}

TEST_CASE("Laying out a frame measures its text, overlay and objects once", "[scene][metrics]")
{
    ApproxTextMeasurer measurer;
    seventhslide::scene::SceneFrame frame;
    frame.text.emplace();
    frame.text->box.font_size = 40;
    SceneTextLine line;
    line.runs = parse_inline_markup("one line");
    frame.text->lines.push_back(line);
    frame.overlay.boxes.push_back(box_of({"Title"}, 500));
    seventhslide::scene::SceneObject object;
    object.text = box_of({"Copyright"}, 500);
    frame.objects.push_back(object);

    seventhslide::scene::lay_out_frame_text(frame, measurer);
    REQUIRE(frame.text->lines[0].metrics.has_value());
    REQUIRE(frame.overlay.boxes[0].layout.has_value());
    REQUIRE(frame.objects[0].text->layout.has_value());

    // What is already measured is left as it is.
    frame.overlay.boxes[0].layout->height = 12345.0;
    seventhslide::scene::lay_out_frame_text(frame, measurer);
    REQUIRE(frame.overlay.boxes[0].layout->height == 12345.0);
}

TEST_CASE("A live frame arrives measured", "[scene][metrics]")
{
    ApproxTextMeasurer measurer;
    seventhslide::session::Session session(measurer);
    seventhslide::model::OutputConfig main{.name = "Main"};
    (void)seventhslide::theme::seed_default_themes(main);
    session.set_outputs({main});
    const seventhslide::model::Song song{.title = "Measured",
                                         .lyrics = "[V1]\nAmazing grace how sweet the sound\n"
                                                   "That saved a wretch like me",
                                         .verse_order = "v1"};
    session.play_song(song, std::string(seventhslide::model::k_default_stack_id));

    const auto frame = session.scene_frame(session.outputs()[0].id);
    REQUIRE(frame);
    REQUIRE(frame->text);
    REQUIRE_FALSE(frame->text->lines.empty());
    CHECK(std::ranges::all_of(frame->text->lines,
                              [](const SceneTextLine& line) { return line.metrics.has_value(); }));
}

TEST_CASE("A chord word wider than a box is cut to fit it", "[scene][metrics][chords]")
{
    // 40 px characters are 20 px wide: five to a 100 px row.
    ApproxTextMeasurer measurer;
    auto box = box_of({"[G]Hallelujah [D]amen"}, 100);
    box.show_chords = true;
    const auto layout = lay_out_overlay(box, measurer);
    REQUIRE(row_texts(layout) == std::vector<std::string>{"Halle", "lujah", "amen"});
    REQUIRE(layout.rows[0].chords.size() == 1);
    CHECK(layout.rows[0].chords[0].text == "G");
    CHECK(layout.rows[1].chords.empty());
    REQUIRE(layout.rows[2].chords.size() == 1);
    CHECK(layout.rows[2].chords[0].text == "D");
    for (const auto& row : layout.rows) {
        CHECK(row.width <= 100);
    }
}

TEST_CASE("A title box wraps as its case shows its words", "[layout][overlay][case]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    const std::string line = "a mighty fortress is our god";
    FontStyle style{.family = "Liberation Sans", .size_px = 40};
    const double typed_w = measurer.measure_width(line, style);
    style.text_case = seventhslide::canvas::TextCase::Upper;
    const double upper_w = measurer.measure_width(line, style);
    REQUIRE(upper_w > typed_w + 20);

    // Wide enough for the line as typed, and not for it in capitals.
    OverlayBox box{{0, 0, (typed_w + upper_w) / 2, 600}, {.font_size = 40}};
    box.lines.push_back(parse_inline_markup(line));
    const auto typed = lay_out_overlay(box, measurer);
    CHECK(typed.rows.size() == 1);
    box.text_case = seventhslide::canvas::TextCase::Upper;
    const auto upper = lay_out_overlay(box, measurer);
    CHECK(upper.rows.size() == 2);
    // The rows keep the words as typed; paint shows them in capitals.
    REQUIRE_FALSE(upper.rows.front().runs.empty());
    CHECK(upper.rows.front().runs.front().text.starts_with("a mighty"));
}

TEST_CASE("A word that keeps its case in a box of capitals is measured as it shows",
          "[layout][overlay][case]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    OverlayBox box = box_of({"Bb"}, 600);
    box.font_family = "Liberation Sans";
    const double as_typed = lay_out_overlay(box, measurer).rows.at(0).width;
    box.text_case = seventhslide::canvas::TextCase::Upper;
    REQUIRE(lay_out_overlay(box, measurer).rows.at(0).width > as_typed + 2);
    box.lines[0][0].style.keep_case = true;
    CHECK(lay_out_overlay(box, measurer).rows.at(0).width == as_typed);
}

TEST_CASE("Words that scroll sideways are on one row, in pieces side by side", "[layout][overlay][scroll]")
{
    ApproxTextMeasurer measurer;
    auto box = box_of({"one two", "", "<size=200>three</size>"}, 100);
    box.scroll = {.on = true, .separator = " - "};
    const auto laid = lay_out_overlay(box, measurer);
    REQUIRE(row_texts(laid) == std::vector<std::string>{"one two - three"});
    // Ten characters of the box's size and five of twice it, on one baseline.
    CHECK(laid.rows[0].width == 10 * 20.0 + 5 * 40.0);
    CHECK(laid.rows[0].runs.front().baseline == laid.rows[0].runs.back().baseline);
    CHECK(laid.height == laid.rows[0].height);

    // 300 words of 5 characters with a space after each: pieces no wider than
    // 1000 px and a space, side by side.
    std::string many;
    for (int i = 0; i < 300; ++i) {
        many += "words ";
    }
    const auto across = [&](const std::string& text) {
        auto ticker = box_of({text.c_str()}, 400);
        ticker.scroll.on = true;
        return lay_out_overlay(ticker, measurer);
    };
    const auto pieces = across(many);
    REQUIRE(pieces.rows.size() > 10);
    double next = 0;
    for (const auto& row : pieces.rows) {
        CHECK(row.width <= 1020.0);
        CHECK(row.x == next);
        next = row.x + row.width;
    }
    CHECK(next == 300 * 6 * 20.0 - 20.0);
    // The same of one long word.
    const auto word = across(std::string(500, 'x'));
    REQUIRE(word.rows.size() == 10);
    CHECK(word.rows.back().x == 9000.0);
    CHECK(word.rows.back().width == 1000.0);

    // Hebrew reads from the right: its first piece is the last across.
    std::string hebrew;
    for (int i = 0; i < 100; ++i) {
        hebrew += "\u05E9\u05DC\u05D5\u05DD ";
    }
    const auto from_right = across(hebrew);
    REQUIRE(from_right.rows.size() > 1);
    CHECK(from_right.rows.back().x == 0.0);
    CHECK(from_right.rows.front().x > from_right.rows.back().x);
}

TEST_CASE("Words that scroll up are one column at their own size", "[layout][overlay][scroll]")
{
    ApproxTextMeasurer measurer;
    auto box = box_of({"one", "two", "three"}, 400);
    box.h = 50;
    const auto plain = lay_out_overlay(box, measurer);
    box.paragraph.columns = 3;
    box.paragraph.shrink_to_fit = true;
    box.scroll = {.on = true, .direction = seventhslide::canvas::ScrollDirection::Up};
    CHECK(lay_out_overlay(box, measurer) == plain);
}

TEST_CASE("Words that scroll cross their box and come round again", "[layout][overlay][scroll]")
{
    using seventhslide::canvas::ScrollDirection;
    using seventhslide::canvas::ScrollStart;
    using seventhslide::layout::scroll_offsets;
    using seventhslide::layout::scroll_over;
    using Offsets = std::vector<double>;

    ApproxTextMeasurer measurer;
    auto box = box_of({"0123456789"}, 500);  // 200 px of words
    const auto at = [&](double ms) {
        return scroll_offsets(box, lay_out_overlay(box, measurer), ms);
    };
    const auto over = [&](double ms) {
        return scroll_over(box, lay_out_overlay(box, measurer), ms);
    };
    box.scroll = {.on = true, .speed = 100, .distance = 50};

    // In from the right edge, the next copy 50 px behind the end of the first.
    CHECK(at(0) == Offsets{500});
    CHECK(at(1000) == Offsets{400});
    CHECK(at(3000) == Offsets{200, 450});
    // The first is out after 700 px and the 20 a letter may lean; from then on
    // it is the same every 250.
    CHECK(at(7000) == Offsets{-200, 50, 300});
    CHECK(at(7200) == Offsets{30, 280});
    CHECK(at(7000 + 1000 * 2500.0) == Offsets{-200, 50, 300});
    CHECK_FALSE(over(1e9));

    // Not moving, they stand at the edge they leave by.
    CHECK(scroll_offsets(box, lay_out_overlay(box, measurer), std::nullopt) == Offsets{0, 250, 500});
    box.scroll.start = ScrollStart::Inside;
    CHECK(at(0) == Offsets{0, 250, 500});

    box.scroll.direction = ScrollDirection::Right;
    CHECK(at(0) == Offsets{300, 50, -200});
    CHECK(at(1000) == Offsets{400, 150, -100});

    box.scroll = {.on = true, .speed = 100, .repeat = false};
    CHECK(at(3000) == Offsets{200});
    CHECK_FALSE(over(7199));
    CHECK(over(7200));
    CHECK(at(7200).empty());
    // Their shadow goes out after them.
    box.effects.text_shadow = {.on = true, .blur = 10, .distance = 30};
    CHECK(at(7500) == Offsets{-250});
    CHECK_FALSE(over(7500));
    CHECK(over(7700));
    box.effects = {};

    // Down, a line 46 px high in a box of 1000.
    box.scroll.direction = ScrollDirection::Down;
    const double line = lay_out_overlay(box, measurer).height;
    CHECK(at(1000) == Offsets{100 - line});
    CHECK_FALSE(over(10 * (1020 + line) - 1));
    CHECK(over(10 * (1020 + line) + 1));

    // No words, and no room between copies: nothing, which is over.
    box = box_of({" "}, 500);
    box.scroll = {.on = true, .distance = 0};
    CHECK(at(5000).empty());
    CHECK(over(0));
}
