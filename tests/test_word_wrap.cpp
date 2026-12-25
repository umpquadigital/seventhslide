#include <catch2/catch_test_macros.hpp>

#include "layout_test_helpers.hpp"
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/layout/text_measurer.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace layout = seventhslide::layout;
namespace model = seventhslide::model;
using layout::PlainWords;
using layout::split_line_to_fit;
using layout::StyledWords;
using layout::wrap_plain_text_to_width;
using model::parse_inline_markup;
using seventhslide::test::len_measure;
using seventhslide::test::run_len;
using seventhslide::test::split_marked_line_to_fit;

namespace {

/// ``text``'s words cut at ``delimiters`` (``chunk_word_runs``), as text.
std::vector<std::string> chunks(std::string_view text, std::string_view delimiters)
{
    const auto words = PlainWords(text);
    std::vector<std::string> out;
    for (const auto& run : layout::chunk_word_runs(words, {0, words.size()}, delimiters)) {
        out.push_back(words.text(run));
    }
    return out;
}

/// ``text``'s words split to fit ``max_rows`` rows. ``text`` has no sentence or
/// clause ends, so this is ``split_word_runs_to_fit``'s last resort: packing.
std::vector<std::string> packed(std::string_view text, double max_w, int max_rows)
{
    const auto words = PlainWords(text);
    std::vector<std::string> out;
    for (const auto& run : layout::split_word_runs_to_fit(words, {0, words.size()}, len_measure, 1,
                                                          max_w, max_rows)) {
        out.push_back(words.text(run));
    }
    return out;
}

/// Ten units per character, and the run's margin after it.
double margin_len(std::string_view text, const model::TextStyle& style)
{
    return static_cast<double>(text.size()) * 10.0 + style.margin_right_pct;
}

/// ``rows`` as text.
std::vector<std::string> texts(const std::vector<model::RichLine>& rows)
{
    std::vector<std::string> out;
    for (const auto& row : rows) {
        out.push_back(model::plain_text(row));
    }
    return out;
}

// Plain words are measured whole and styled words run by run: neither kind of
// line can be handed to the other's measurer.
template <class Words>
concept wraps_by_runs = requires(const Words& words, const layout::RunMeasurer& measure) {
    layout::wrap_word_runs(words, 0, 1, measure, 1.0);
};
template <class Words>
concept wraps_to_styled_rows = requires(const Words& words, const layout::RunMeasurer& measure) {
    layout::wrap_styled_rows(words, {}, measure, 1.0);
    layout::wrap_styled_rows(words, {}, measure, 1.0, 1.0);
};
template <class Words>
concept counts_rows = requires(const Words& words, const layout::RunMeasurer& measure) {
    layout::wrapped_row_count(words, {}, measure, 1.0);
};
template <class Words>
concept finds_wide_words = requires(const Words& words, const layout::RunMeasurer& measure) {
    layout::has_word_wider_than(words, {}, measure, 1.0);
};
template <class Words>
concept wraps_whole = requires(const Words& words, const layout::WidthMeasurer& measure) {
    layout::wrap_word_runs(words, 0, 1, measure, 1.0);
};
template <class Words>
concept splits_whole = requires(const Words& words, const layout::WidthMeasurer& measure) {
    layout::split_word_runs_to_fit(words, {}, measure, 1, 1.0, 1.0);
};

static_assert(wraps_by_runs<StyledWords>);
static_assert(!wraps_by_runs<PlainWords>);
static_assert(wraps_to_styled_rows<StyledWords>);
static_assert(!wraps_to_styled_rows<PlainWords>);
static_assert(counts_rows<StyledWords>);
static_assert(!counts_rows<PlainWords>);
static_assert(finds_wide_words<StyledWords>);
static_assert(!finds_wide_words<PlainWords>);
static_assert(wraps_whole<PlainWords>);
static_assert(!wraps_whole<StyledWords>);
// The shared base is made only as one of the two, so neither is cut down to it.
static_assert(!std::is_default_constructible_v<layout::LineWords>);
static_assert(!std::is_constructible_v<layout::LineWords, const StyledWords&>);
static_assert(splits_whole<PlainWords>);
static_assert(!splits_whole<StyledWords>);

}  // namespace

TEST_CASE("wrap_plain_text_to_width fills each row as far as it goes", "[layout][wrap]")
{
    REQUIRE(wrap_plain_text_to_width("", len_measure, 10) == std::vector<std::string>{""});
    REQUIRE(wrap_plain_text_to_width("   ", len_measure, 10) == std::vector<std::string>{""});
    REQUIRE(wrap_plain_text_to_width("hello", len_measure, 10)
            == std::vector<std::string>{"hello"});
    REQUIRE(wrap_plain_text_to_width("aa bb", len_measure, 10)
            == std::vector<std::string>{"aa bb"});
    REQUIRE(wrap_plain_text_to_width("aaaa bbbb cccc", len_measure, 5)
            == std::vector<std::string>{"aaaa", "bbbb", "cccc"});
    REQUIRE(wrap_plain_text_to_width("one two three four five six", len_measure, 10)
            == std::vector<std::string>{"one two", "three four", "five six"});
    REQUIRE(wrap_plain_text_to_width("abcdefghij next", len_measure, 5)
            == std::vector<std::string>{"abcde", "fghij", "next"});
}

TEST_CASE("chunk_word_runs splits at sentence and clause ends", "[layout][wrap]")
{
    REQUIRE(chunks("Hello world. How are you? Fine!", ".!?")
            == std::vector<std::string>{"Hello world.", "How are you?", "Fine!"});
    // An abbreviation's period splits too.
    REQUIRE(chunks("Mr. Smith went home. Yes.", ".!?")
            == std::vector<std::string>{"Mr.", "Smith went home.", "Yes."});
    REQUIRE(chunks("One, two; three, four", ";,")
            == std::vector<std::string>{"One,", "two;", "three,", "four"});
    REQUIRE(chunks("Say \"hi.\" Then go.", ".!?")
            == std::vector<std::string>{"Say \"hi.\"", "Then go."});
}

TEST_CASE("split_word_runs_to_fit packs words into pieces of whole rows", "[layout][wrap]")
{
    // Nothing to split is one empty piece.
    REQUIRE(packed("", 10, 2) == std::vector<std::string>{""});
    REQUIRE(packed("   ", 10, 2) == std::vector<std::string>{""});
    REQUIRE(packed("aa bb", 10, 1) == std::vector<std::string>{"aa bb"});
    REQUIRE(packed("aaaa bbbb cccc", 5, 1)
            == std::vector<std::string>{"aaaa", "bbbb", "cccc"});
    REQUIRE(packed("aaaa bbbb cccc", 5, 2) == std::vector<std::string>{"aaaa bbbb", "cccc"});
    REQUIRE(packed("abcdefghij next", 5, 1) == std::vector<std::string>{"abcdefghij", "next"});

    const std::string text = "one two three four five six seven eight nine ten";
    constexpr double max_w = 12;
    constexpr int max_vl = 2;
    for (const auto& sub : packed(text, max_w, max_vl)) {
        const auto wrapped = wrap_plain_text_to_width(sub, len_measure, max_w);
        REQUIRE(static_cast<int>(wrapped.size()) <= max_vl);
    }
}

TEST_CASE("split_word_runs_to_fit splits by what a caller says fits", "[layout][wrap]")
{
    // Asking after the words' own wrap gives the pieces a row builder gives.
    for (const char* text : {"one two three four five six seven eight nine ten",
                             "One two. Three four five, six seven; eight nine ten!",
                             "abcdefghij next word", "solo"}) {
        const auto words = PlainWords(text);
        for (const int max_rows : {1, 2, 3}) {
            const layout::RunFits fits = [&](layout::WrapRun run) {
                const auto rows = layout::wrap_word_runs(words, run.start, run.end, len_measure, 12);
                return static_cast<int>(rows.size()) <= max_rows;
            };
            INFO(text << " / " << max_rows);
            CHECK(layout::split_word_runs_to_fit(words, {0, words.size()}, fits)
                  == layout::split_word_runs_to_fit(words, {0, words.size()}, len_measure, 1, 12,
                                                    max_rows));
        }
    }
}

TEST_CASE("A word wider than the box is cut across rows", "[layout][wrap]")
{
    // Plain text: a character a pixel.
    REQUIRE(wrap_plain_text_to_width("ab cdefghijklmno pq", len_measure, 5)
            == std::vector<std::string>{"ab", "cdefg", "hijkl", "mno", "pq"});
    // A cut word's last piece shares its row with the next word.
    REQUIRE(wrap_plain_text_to_width("abcdefg h", len_measure, 5)
            == std::vector<std::string>{"abcde", "fg h"});
    // A width of nothing cuts no word.
    REQUIRE(wrap_plain_text_to_width("ab cd", len_measure, 0) == std::vector<std::string>{"ab", "cd"});

    // Marked text keeps its styles across the cut, and one wide character stays.
    REQUIRE(layout::wrap_marked_text_to_width("<b>abcdefgh</b> i", run_len, 5)
            == std::vector<std::string>{"<b>abcde</b>", "<b>fgh</b> i"});
    REQUIRE(layout::wrap_marked_text_to_width("abc", run_len, 0.5)
            == std::vector<std::string>{"a", "b", "c"});
    // Words that fit are not touched, and neither is the only row of one.
    REQUIRE(layout::wrap_marked_text_to_width("<b>abc</b> de", run_len, 6)
            == std::vector<std::string>{"<b>abc</b> de"});
}

TEST_CASE("split_line_to_fit cuts at sentence and clause ends before any other word", "[layout][wrap]")
{
    REQUIRE(split_line_to_fit("aa bb", len_measure, 12, 10, 100)
            == std::vector<std::string>{"aa bb"});
    // A marked line is measured without its tags, and each piece keeps its styles.
    REQUIRE(split_marked_line_to_fit("<b>aa</b> bb", run_len, 12, 10, 100)
            == std::vector<std::string>{"<b>aa</b> bb"});
    REQUIRE(split_marked_line_to_fit("<b>aaaa</b> bbbb cccc dddd", run_len, 10, 5, 10)
            == std::vector<std::string>{"<b>aaaa</b>", "bbbb", "cccc", "dddd"});
    REQUIRE(split_line_to_fit("aaaa bbbb cccc dddd", len_measure, 10, 5, 10)
            == std::vector<std::string>{"aaaa", "bbbb", "cccc", "dddd"});
    REQUIRE(
        split_line_to_fit("Hello there friend. More words here now.", len_measure, 10, 12, 10)
        == std::vector<std::string>{"Hello there", "friend.", "More words", "here now."});
    REQUIRE(
        split_line_to_fit(
            "Hello there friend, more words here now and again.", len_measure, 10, 15, 10)
        == std::vector<std::string>{
            "Hello there", "friend,", "more words here", "now and again."});
}

TEST_CASE("bind_measurer works with ApproxTextMeasurer", "[layout][wrap]")
{
    layout::ApproxTextMeasurer approx;
    layout::FontStyle style{.family = "x", .size_px = 20.0};  // 10 px per char
    auto measure = layout::bind_measurer(approx, style);
    // "aaaa" = 40, "bbbb" = 40 -> each alone under width 45
    REQUIRE(wrap_plain_text_to_width("aaaa bbbb", measure, 45.0)
            == std::vector<std::string>{"aaaa", "bbbb"});
}

TEST_CASE("A margin is the space after its run, and a row may break there", "[layout][wrap]")
{
    const auto words = StyledWords::spans(parse_inline_markup("<gap=5>3:1</gap> In"));
    REQUIRE(words.size() == 2);
    // 35 for the number and its margin, no space, 20 for "In".
    CHECK(words.width(0, 2, margin_len) == 55.0);
    CHECK(texts(layout::wrap_styled_rows(words, {0, 2}, margin_len, 40.0))
          == std::vector<std::string>{"3:1", "In"});

    // A gap of nothing is no space either.
    const auto touching = StyledWords::spans(parse_inline_markup("<gap=0>3:1</gap> In"));
    CHECK(touching.width(0, 2, margin_len) == 50.0);
}

TEST_CASE("A run whose margin is its space is never cut", "[layout][wrap]")
{
    const auto words = StyledWords::spans(parse_inline_markup("<gap=5>3:176</gap> In"));
    CHECK(texts(layout::wrap_styled_rows(words, {0, 2}, margin_len, 30.0))
          == std::vector<std::string>{"3:176", "In"});
}

TEST_CASE("Marked words are joined by one space, spans by what was typed", "[layout][wrap]")
{
    // One space, in the style of the first character of what stood there.
    const std::string typed = "  <b>one </b>\t two  ";
    CHECK(StyledWords::marked(typed).text({0, 2}) == "<b>one </b>two");
    CHECK(StyledWords::spans(parse_inline_markup(typed)).text({0, 2}) == "<b>one </b>\t two");

    // A margin that is a space ends a word of spans only.
    const std::string verse = "<gap=5>3:1</gap>In";
    CHECK(StyledWords::marked(verse).size() == 1);
    CHECK(StyledWords::spans(parse_inline_markup(verse)).size() == 2);
}

TEST_CASE("Part of a line wraps to its own words, a wide one cut", "[layout][wrap]")
{
    using Rows = std::vector<std::string>;
    const auto words = StyledWords::marked("one abcdefgh two three");
    const auto rows_of = [&](double max_width_px, std::optional<double> first_width_px = {}) {
        return texts(layout::wrap_styled_rows(words, {1, 3}, run_len, max_width_px, first_width_px));
    };
    CHECK(rows_of(5) == Rows{"abcde", "fgh", "two"});
    CHECK(rows_of(7) == Rows{"abcdefg", "h two"});
    CHECK(rows_of(5, 3) == Rows{"abc", "defgh", "two"});
    CHECK(rows_of(3, 7) == Rows{"abcdef", "gh", "two"});
    // A width of nothing cuts no word.
    CHECK(rows_of(0) == Rows{"abcdefgh", "two"});
    CHECK(rows_of(0, 0) == Rows{"abcdefgh", "two"});
}

TEST_CASE("Splitting re-wraps a run only for a word too wide to count as a row", "[layout][wrap]")
{
    std::string line = "1:1";
    for (int i = 0; i < 60; ++i) {
        line += " word";
    }
    std::size_t calls = 0;
    const layout::WidthMeasurer measure = [&](std::string_view text) {
        ++calls;
        return static_cast<double>(text.size()) * 10.0;
    };
    const auto pieces = split_line_to_fit(line, measure, 40, 200.0, 200.0);
    CHECK(pieces.size() > 1);
    CHECK(calls < 300);  // about one for each word, twice, not one for each word per row
}

TEST_CASE("An indented paragraph cuts a word only when its first row is too narrow for it",
          "[layout][wrap]")
{
    // Every word fits the first row: none is cut, part of a line included.
    const auto words = StyledWords::spans(parse_inline_markup("one two three four"));
    CHECK(texts(layout::wrap_styled_rows(words, {1, 4}, margin_len, 110.0, 60.0))
          == std::vector<std::string>{"two", "three four"});
    // A word wider than the first row is cut to it, and its rest goes on.
    const auto wide = StyledWords::spans(parse_inline_markup("abcdefgh ij"));
    CHECK(texts(layout::wrap_styled_rows(wide, {0, 2}, margin_len, 100.0, 50.0))
          == std::vector<std::string>{"abcde", "fgh ij"});
}
