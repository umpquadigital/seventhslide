#include <catch2/catch_test_macros.hpp>

#include "font_fixtures.hpp"
#include "test_qt_app.hpp"
#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/build/song_layout.hpp>
#include <seventhslide/fonts/font_registry.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/layout/slide_grouper.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/scene/scene_builder.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::layout::ITextMeasurer;
using seventhslide::layout::FontStyle;
using seventhslide::layout::SlideGrouper;
using seventhslide::layout::build_line_to_slide;
using seventhslide::build::compute_song_layout;
using seventhslide::test::resolved_from_flat;
using seventhslide::test::load_json;

namespace {

std::filesystem::path fixtures_dir()
{
    return seventhslide::test::fixtures_dir("layout");
}

using seventhslide::test::LenTextMeasurer;

void require_groups_match(const nlohmann::json& exp, const auto& groups)
{
    seventhslide::test::require_slide_groups(exp, groups);
}

}  // namespace

TEST_CASE("SlideGrouper matches the golden packing fixture", "[layout][grouper]")
{
    const auto doc = load_json(fixtures_dir() / "slide_grouper.expected.json");
    for (const auto& case_j : doc) {
        INFO(case_j.at("name").get<std::string>());
        SlideGrouper g(
            case_j.at("max_visual_px").get<int>(),
            case_j.at("follow_lines").get<int>(),
            case_j.at("prevent_mixed_active").get<bool>());
        int i = 0;
        for (const auto& line : case_j.at("lines")) {
            g.add_line(
                i++,
                line.at("base").get<int>(),
                line.at("active").get<int>(),
                line.at("verse").get<int>());
        }
        g.flush_buffer();
        require_groups_match(case_j.at("groups"), g.take_groups());
    }
}

TEST_CASE("Active lines that do not fit wait for the next slide", "[layout][grouper][follow]")
{
    // Two active lines a slide, 100 px high: the second cannot join the first.
    SlideGrouper g(100, 2, false);
    g.add_line(0, 80, 80, 0);
    g.add_line(1, 80, 80, 0);
    g.add_line(2, 10, 10, 0);
    g.add_line(3, 10, 10, 0);
    g.flush_buffer();

    const auto groups = g.take_groups();
    REQUIRE(groups.size() == 3);
    CHECK(groups[0].indices == std::vector<int>{0});
    CHECK(groups[0].active_count == 1);
    CHECK(groups[1].indices == std::vector<int>{1, 2, 3});
    CHECK(groups[1].active_count == 2);
    CHECK(groups[2].indices == std::vector<int>{3});
    CHECK(groups[2].active_count == 1);

    // Too big as an active line, it can still show following in the room left.
    SlideGrouper bigger(100, 2, false);
    bigger.add_line(0, 50, 60, 0);
    bigger.add_line(1, 30, 60, 0);
    bigger.add_line(2, 30, 60, 0);
    bigger.flush_buffer();
    const auto bigger_groups = bigger.take_groups();
    REQUIRE(bigger_groups.size() == 3);
    CHECK(bigger_groups[0].indices == std::vector<int>{0, 1});
    CHECK(bigger_groups[0].active_count == 1);
    CHECK(bigger_groups[1].indices == std::vector<int>{1, 2});
    CHECK(bigger_groups[1].active_count == 1);
    CHECK(bigger_groups[2].indices == std::vector<int>{2});
}

TEST_CASE("Active lines alone fill a slide when no others are to show", "[layout][grouper][follow]")
{
    // Two active lines a slide, with room for all of them.
    const auto grouped = [](bool no_mixed_tops) {
        SlideGrouper g(100, 2, no_mixed_tops, true);
        for (int i = 0; i < 4; ++i) {
            g.add_line(i, 10, 10, i < 3 ? 0 : 1);
        }
        g.flush_buffer();
        return g.take_groups();
    };
    const auto pairs = grouped(false);
    REQUIRE(pairs.size() == 2);
    CHECK(pairs[0].indices == std::vector<int>{0, 1});
    CHECK(pairs[1].indices == std::vector<int>{2, 3});
    CHECK(pairs[1].active_count == 2);

    const auto by_verse = grouped(true);
    REQUIRE(by_verse.size() == 3);
    CHECK(by_verse[1].indices == std::vector<int>{2});
    CHECK(by_verse[2].indices == std::vector<int>{3});

    // Too big for two: the second waits, and does not show following.
    SlideGrouper tight(100, 2, false, true);
    tight.add_line(0, 50, 60, 0);
    tight.add_line(1, 30, 60, 0);
    tight.flush_buffer();
    const auto apart = tight.take_groups();
    REQUIRE(apart.size() == 2);
    CHECK(apart[0].indices == std::vector<int>{0});
    CHECK(apart[1].indices == std::vector<int>{1});
}

TEST_CASE("build_line_to_slide uses last group containing line", "[layout][grouper]")
{
    std::vector<seventhslide::layout::SlideGroup> groups{
        {.indices = {0, 1}, .active_count = 1},
        {.indices = {1, 2}, .active_count = 1},
        {.indices = {2}, .active_count = 1},
    };
    REQUIRE(build_line_to_slide(groups, 3) == std::vector<int>{0, 1, 2});
}

TEST_CASE("compute_song_layout matches the golden fixture", "[layout][grouper]")
{
    const auto doc = load_json(fixtures_dir() / "song_layout.expected.json");
    LenTextMeasurer measurer;

    for (const auto& case_j : doc) {
        INFO(case_j.at("id").get<std::string>());
        const auto& opts = case_j.at("opts");
        nlohmann::json look = {
            {"font_family", "X"},
            {"balance_wrapped_lines", false},
            {"width_px", opts.contains("width_px") ? opts.at("width_px").get<int>() : 200},
            {"height_px", opts.contains("height_px") ? opts.at("height_px").get<int>() : 200},
            {"font_size", opts.contains("font_size") ? opts.at("font_size").get<int>() : 10},
        };
        for (const char* key : {"follow_lines", "fluid_slides", "verse_gap",
                                "prevent_mixed_active", "show_chords"}) {
            if (opts.contains(key)) {
                look[key] = opts.at(key);
            }
        }
        const auto theme = resolved_from_flat(look);

        const auto result = compute_song_layout(
            theme,
            measurer,
            case_j.at("lyrics").get<std::string>(),
            case_j.at("verse_order").get<std::string>(),
            case_j.at("suppress_titles").get<bool>());

        const auto& exp = case_j.at("result");
        REQUIRE(result.verse_codes == exp.at("verse_codes").get<std::vector<std::string>>());

        std::vector<std::string> texts;
        std::vector<int> verse_indices;
        std::vector<std::string> labels;
        for (const auto& line : result.lines) {
            texts.push_back(line.text);
            verse_indices.push_back(line.verse_index);
            labels.push_back(line.label);
        }
        REQUIRE(texts == exp.at("all_lines").get<std::vector<std::string>>());
        REQUIRE(verse_indices == exp.at("verse_indices").get<std::vector<int>>());
        REQUIRE(labels == exp.at("line_labels").get<std::vector<std::string>>());
        require_groups_match(exp.at("groups"), result.groups);
        REQUIRE(result.line_to_slide.size() == result.lines.size());
    }
}

TEST_CASE("compute_song_layout works with ApproxTextMeasurer", "[layout][grouper]")
{
    ApproxTextMeasurer approx;
    const auto theme = resolved_from_flat({
        {"width_px", 400},
        {"height_px", 300},
        {"font_size", 20},
        {"font_family", "X"},
    });
    const auto result = compute_song_layout(
        theme, approx, "---[Verse:1]---\nHello\nWorld\n", "v1");
    REQUIRE(result.lines.size() == 2);
    REQUIRE_FALSE(result.groups.empty());
}

TEST_CASE("Main theme Holy line wraps at EB Garamond 110", "[layout][wrap][regression]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::fonts::FontRegistry fonts;
    seventhslide::test::use_shipped_fonts(fonts);
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    const auto theme = resolved_from_flat({
        {"width_px", 1690},
        {"height_px", 600},
        {"font_family", "EB Garamond"},
        {"font_size", 110},
        {"follow_lines", 0},
        {"balance_wrapped_lines", false},
        {"box_x", 115},
        {"box_y", 226},
        {"highlight_color", "#ffffff"},
        {"align", "center"},
        {"valign", "center"},
    });

    const std::string line =
        "Early in the morning our song shall rise to Thee;";
    const std::string lyrics = "---[Verse:1]---\n" + line + "\n";

    const auto result = compute_song_layout(theme, measurer, lyrics, "v1");
    REQUIRE_FALSE(result.lines.empty());

    const auto& ln = result.lines[0];
    REQUIRE(ln.text.find("Early in the morning") != std::string::npos);

    // avail_w = full box width (padding removed). At 110px this lyric must wrap.
    const auto measure = seventhslide::layout::bind_measurer(
        measurer,
        seventhslide::layout::FontStyle{.family = "EB Garamond", .size_px = 110});
    const double full_w = measure(line);
    INFO("full_w=" << full_w << " avail=1690 fragments=" << ln.wrap_fragments.size());
    REQUIRE(full_w > 1690.0);
    REQUIRE(ln.wrap_fragments.size() > 1);

    // Scene must emit multiple visual lines.
    seventhslide::build::OutputRuntime rt;
    rt.name = "Main";
    rt.layout = result;
    rt.theme = theme;
    // One group covering the line.
    REQUIRE_FALSE(result.groups.empty());

    seventhslide::scene::SceneFrameRequest req{
        rt, seventhslide::scene::SceneMode::Song, 1920, 1080, 0, {}, &measurer};
    auto frame = seventhslide::scene::build_scene_frame(req);
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() > 1);
}

TEST_CASE("A song wraps as its box's case shows it", "[layout][wrap][case]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::fonts::FontRegistry fonts;
    seventhslide::test::use_shipped_fonts(fonts);
    seventhslide::layout::QtTextMeasurer measurer(fonts);

    const std::string line = "A mighty fortress is our God, a bulwark never failing";
    seventhslide::layout::FontStyle style{.family = "Liberation Sans", .size_px = 60};
    const double typed_w = measurer.measure_width(line, style);
    style.text_case = seventhslide::canvas::TextCase::Upper;
    const double upper_w = measurer.measure_width(line, style);
    REQUIRE(upper_w > typed_w + 20);

    // A box wide enough for the line as typed, and not for it in capitals.
    auto theme = resolved_from_flat({
        {"width_px", static_cast<int>((typed_w + upper_w) / 2)},
        {"height_px", 600},
        {"font_family", "Liberation Sans"},
        {"font_size", 60},
        {"follow_lines", 0},
        {"balance_wrapped_lines", false},
    });
    const std::string lyrics = "---[Verse:1]---\n" + line + "\n";
    const auto typed = compute_song_layout(theme, measurer, lyrics, "v1");
    REQUIRE_FALSE(typed.lines.empty());
    CHECK(typed.lines[0].wrap_fragments.size() <= 1);

    theme.song.text_case = seventhslide::canvas::TextCase::Upper;
    const auto upper = compute_song_layout(theme, measurer, lyrics, "v1");
    REQUIRE_FALSE(upper.lines.empty());
    CHECK(upper.lines[0].wrap_fragments.size() > 1);
    // The words are kept as typed.
    CHECK(upper.lines[0].text.find("A mighty fortress") != std::string::npos);
}

TEST_CASE("needs_verse_gap separates verses only when fluid slides ask for it", "[layout][song]")
{
    using seventhslide::build::needs_verse_gap;
    seventhslide::build::LayoutResult layout;
    layout.verse_codes = {"v1a", "v1b", "c1"};
    for (int verse : {0, 1, 2}) {
        seventhslide::build::LayoutLine line;
        line.verse_index = verse;
        layout.lines.push_back(line);
    }

    REQUIRE(needs_verse_gap(layout, true, 20, 2, 1));         // v1b -> c1
    REQUIRE_FALSE(needs_verse_gap(layout, true, 20, 1, 0));   // sections of one verse
    REQUIRE_FALSE(needs_verse_gap(layout, false, 20, 2, 1));  // fluid slides off
    REQUIRE_FALSE(needs_verse_gap(layout, true, 0, 2, 1));    // no gap configured
    REQUIRE_FALSE(needs_verse_gap(layout, true, 20, 3, 1));   // out of range
}

namespace {

using seventhslide::build::LayoutLine;
using seventhslide::build::LayoutResult;
using seventhslide::layout::SlideGroup;
using seventhslide::theme::UpcomingShows;

/// A layout of ``texts`` (``"T"`` a title line) grouped as ``groups``.
[[nodiscard]] LayoutResult layout_of(const std::vector<std::string>& texts,
                                     std::vector<SlideGroup> groups)
{
    LayoutResult out;
    for (const auto& text : texts) {
        LayoutLine ln;
        ln.is_title = text == "T";
        ln.text = ln.is_title ? std::string() : text;
        out.lines.push_back(std::move(ln));
    }
    out.groups = std::move(groups);
    return out;
}

[[nodiscard]] SlideGroup group(std::vector<int> indices, int active, bool title = false,
                               int owner = -1)
{
    return {.indices = std::move(indices), .active_count = active, .is_title = title,
            .owner_line = owner};
}

using Lines = std::vector<std::string>;

}  // namespace

TEST_CASE("An upcoming lines box shows the next slide's own lines", "[layout][song][upcoming]")
{
    using seventhslide::build::upcoming_lines;
    // Paging: two slides of two lines.
    const auto paged = layout_of({"a", "b", "c", "d"}, {group({0, 1}, 2), group({2, 3}, 2)});
    CHECK(upcoming_lines(paged, 0, UpcomingShows::NextSlide, 2) == Lines{"c", "d"});
    // Nothing after the last slide, or for a slide there is not.
    CHECK(upcoming_lines(paged, 1, UpcomingShows::NextSlide, 2).empty());
    CHECK(upcoming_lines(paged, 2, UpcomingShows::NextSlide, 2).empty());
    CHECK(upcoming_lines(paged, -1, UpcomingShows::NextSlide, 2).empty());

    // Follow lines: a slide's own lines are its active ones, not those it
    // shows following them.
    const auto follow = layout_of({"a", "b", "c", "d"},
                                  {group({0, 1, 2}, 1), group({1, 2, 3}, 1), group({2, 3}, 1),
                                   group({3}, 1)});
    CHECK(upcoming_lines(follow, 0, UpcomingShows::NextSlide, 9) == Lines{"b"});
    CHECK(upcoming_lines(follow, 0, UpcomingShows::NextLines, 2) == Lines{"b", "c"});

    // A title slide (its own line, and the first lyric slide's lines
    // borrowed below it) is followed by that first lyric slide; one in the
    // middle of a song is passed over.
    const auto titled = layout_of({"T", "a", "b", "T", "c"},
                                  {group({1, 2}, 0, true, 0), group({1, 2}, 2),
                                   group({3}, 1, true, 3), group({4}, 1)});
    CHECK(upcoming_lines(titled, 0, UpcomingShows::NextSlide, 2) == Lines{"a", "b"});
    CHECK(upcoming_lines(titled, 0, UpcomingShows::NextLines, 1) == Lines{"a"});
    CHECK(upcoming_lines(titled, 1, UpcomingShows::NextSlide, 2) == Lines{"c"});
    CHECK(upcoming_lines(titled, 1, UpcomingShows::NextLines, 5) == Lines{"c"});
    CHECK(upcoming_lines(titled, 2, UpcomingShows::NextSlide, 2) == Lines{"c"});
    CHECK(upcoming_lines(titled, 2, UpcomingShows::NextLines, 5) == Lines{"c"});

    // A slide with no lines of its own (another output's breaks make it, for
    // a line only that one shows) goes on from the slide before it.
    const auto gap = layout_of({"a", "b", "c"}, {group({0}, 1), group({}, 0), group({1, 2}, 2)});
    CHECK(upcoming_lines(gap, 1, UpcomingShows::NextLines, 2) == Lines{"b", "c"});
    CHECK(upcoming_lines(gap, 1, UpcomingShows::NextSlide, 2) == Lines{"b", "c"});
}

TEST_CASE("An upcoming lines box counts the lines after the slide's own", "[layout][song][upcoming]")
{
    using seventhslide::build::upcoming_lines;
    // Two sections, the second's lines on slides of their own. A blank line
    // (chords alone, where they are shown) is passed over and not counted;
    // the parts of a split line each count; inline styles are kept.
    const auto layout = layout_of({"a", "b", "", "<b>c</b>", "d (1/2)", "d (2/2)"},
                                  {group({0, 1}, 2), group({2, 3}, 2), group({4, 5}, 2)});
    CHECK(upcoming_lines(layout, 0, UpcomingShows::NextLines, 1) == Lines{"<b>c</b>"});
    CHECK(upcoming_lines(layout, 0, UpcomingShows::NextLines, 3)
          == Lines{"<b>c</b>", "d (1/2)", "d (2/2)"});
    CHECK(upcoming_lines(layout, 0, UpcomingShows::NextSlide, 9) == Lines{"<b>c</b>"});
    // Fewer near the end; none after the last line.
    CHECK(upcoming_lines(layout, 1, UpcomingShows::NextLines, 9) == Lines{"d (1/2)", "d (2/2)"});
    CHECK(upcoming_lines(layout, 2, UpcomingShows::NextLines, 9).empty());
}

TEST_CASE("An upcoming lines box shows a laid-out song's lines without chords",
          "[layout][song][upcoming]")
{
    using seventhslide::build::upcoming_lines;
    ApproxTextMeasurer m;
    // A box that shows chords; a line of chords alone is a blank line in it.
    auto theme = resolved_from_flat(nlohmann::json{{"font_size", 40}});
    theme.song.show_chords = true;
    const auto layout = compute_song_layout(
        theme, m,
        "---[Verse:1]---\n[G]One line\nTwo [C]line\n---[Chorus:1]---\nThree [D]line\n[G]\nFour line\n",
        "v1 c1");
    REQUIRE(layout.groups.size() >= 2);
    // Every line after the first slide's own, in order, without chords or
    // the blank one.
    const auto rest = upcoming_lines(layout, 0, UpcomingShows::NextLines, 9);
    const Lines all{"One line", "Two line", "Three line", "Four line"};
    REQUIRE_FALSE(rest.empty());
    REQUIRE(rest.size() < all.size());
    CHECK(rest == Lines(all.end() - static_cast<std::ptrdiff_t>(rest.size()), all.end()));
    const auto next = upcoming_lines(layout, 0, UpcomingShows::NextSlide, 9);
    REQUIRE_FALSE(next.empty());
    CHECK(next.front() == rest.front());
}

TEST_CASE("Syllables wider than the box are split between slides by the rows they are drawn in",
          "[layout][song][chords]")
{
    // Three syllables of ten 20 px characters in a box five wide: two rows
    // each, 75 px a row (48 px lyric, 27 px chord row), two rows a slide.
    ApproxTextMeasurer measurer;
    const auto theme = resolved_from_flat({{"font_family", "X"}, {"font_size", 40}, {"width_px", 100},
                                           {"height_px", 160}, {"show_chords", true}});
    const auto layout = compute_song_layout(
        theme, measurer, "---[Verse:1]---\n[G]abcdefghij[C]klmnopqrst[D]uvwxyzabcd\n", "v1");
    REQUIRE(layout.lines.size() == 3);
    CHECK(layout.lines[0].chord_text == "[G]abcdefghij");
    CHECK(layout.lines[1].chord_text == "[C]klmnopqrst");
    CHECK(layout.lines[2].chord_text == "[D]uvwxyzabcd");
    for (const auto& line : layout.lines) {
        CHECK(line.base_height_px == 150);
    }
}
