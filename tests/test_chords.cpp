#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/note.hpp>
#include <seventhslide/music/transpose.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::layout::ChordItemKind;
using seventhslide::layout::ChordLine;
using seventhslide::layout::has_chords;
using seventhslide::layout::parse_chord_line;
using seventhslide::layout::lyric_without_chords;
using seventhslide::layout::strip_chords;

namespace {

std::filesystem::path fixtures_dir()
{
    return seventhslide::test::fixtures_dir("chords");
}

using seventhslide::test::load_json;

void require_line_matches(const ChordLine& line, const nlohmann::json& items)
{
    REQUIRE(line.items.size() == items.size());
    for (std::size_t i = 0; i < line.items.size(); ++i) {
        const auto& got = line.items[i];
        const auto& exp = items[i];
        const std::string kind = exp.at("kind").get<std::string>();
        if (kind == "space") {
            REQUIRE(got.kind == ChordItemKind::Space);
            continue;
        }
        REQUIRE(got.kind == ChordItemKind::Cell);
        REQUIRE(got.cell.syllable == exp.at("syllable").get<std::string>());
        REQUIRE(got.cell.style.bold == exp.at("style").at("bold").get<bool>());
        REQUIRE(got.cell.style.italic == exp.at("style").at("italic").get<bool>());
        REQUIRE(got.cell.style.underline == exp.at("style").at("underline").get<bool>());
        if (exp.at("chord").is_null()) {
            REQUIRE_FALSE(got.cell.chord.has_value());
        } else {
            REQUIRE(got.cell.chord.has_value());
            REQUIRE(*got.cell.chord == exp.at("chord").get<std::string>());
        }
    }
}

}  // namespace

TEST_CASE("has_chords / strip_chords", "[layout][chords]")
{
    REQUIRE_FALSE(has_chords("Hello"));
    REQUIRE(has_chords("[C]Hello"));
    REQUIRE(has_chords("[]"));
    REQUIRE_FALSE(has_chords("[unclosed"));

    REQUIRE(strip_chords("[C]Hello [G]world") == "Hello world");
    REQUIRE(strip_chords("no chords") == "no chords");

    REQUIRE(lyric_without_chords("  [A]word  ") == "word");
    REQUIRE(lyric_without_chords("[C]  Hi   there") == "Hi there");
}

TEST_CASE("parse_chord_line matches the golden fixture", "[layout][chords]")
{
    const auto doc = load_json(fixtures_dir() / "chord_lines.expected.json");
    REQUIRE(doc.is_array());
    for (const auto& case_j : doc) {
        INFO("input=" << case_j.at("input").get<std::string>());
        const auto input = case_j.at("input").get<std::string>();
        REQUIRE(has_chords(input) == case_j.at("has_chords").get<bool>());
        REQUIRE(strip_chords(input) == case_j.at("strip_chords").get<std::string>());
        REQUIRE(lyric_without_chords(input)
                == case_j.at("plain_measure").get<std::string>());
        require_line_matches(parse_chord_line(input), case_j.at("items"));
    }
}

TEST_CASE("chord cells show typographic accidentals", "[layout][chords]")
{
    const auto line = parse_chord_line("[F#]x");
    REQUIRE(line.items.size() == 1);
    REQUIRE(*line.items[0].cell.chord == "F♯");
    REQUIRE(line.items[0].cell.syllable == "x");

    const auto day = parse_chord_line("[Bb]Day");
    REQUIRE(*day.items[0].cell.chord == "B♭");
}

TEST_CASE("text in brackets that is no chord name shows as written", "[layout][chords]")
{
    // Only a chord name's sharps and flats are shown as signs: the b of
    // "break" is a letter, and "#1" no sharp.
    const auto line = parse_chord_line("[break]Day [#1]one [Bm7b5]two");
    std::vector<std::string> chords;
    for (const auto& item : line.items) {
        if (item.kind == ChordItemKind::Cell && item.cell.chord) {
            chords.push_back(*item.cell.chord);
        }
    }
    REQUIRE(chords == std::vector<std::string>{"break", "#1", "Bm7♭5"});
}

// Chord mode only understood <b>/<i>/<u>; any other tag became part
// of a syllable and was painted as text.
TEST_CASE("chord cells take every inline style and show no tags", "[layout][chords]")
{
    const ChordLine line = parse_chord_line(
        "<color=#ff0000>[G]Amazing</color> <font=Open Sans>[D]grace</font> <b>how</b>");
    std::vector<const seventhslide::layout::ChordCell*> cells;
    for (const auto& it : line.items) {
        if (it.kind == ChordItemKind::Cell) {
            cells.push_back(&it.cell);
        }
    }
    REQUIRE(cells.size() == 3);
    for (const auto* cell : cells) {
        INFO(cell->syllable);
        CHECK(cell->syllable.find('<') == std::string::npos);
    }
    CHECK(cells[0]->syllable == "Amazing");
    CHECK(cells[0]->chord == std::optional<std::string>("G"));
    CHECK(cells[0]->style.color == "#ff0000");
    CHECK(cells[1]->syllable == "grace");
    CHECK(cells[1]->style.font_family == "Open Sans");
    CHECK(cells[2]->syllable == "how");
    CHECK(cells[2]->style.bold);
}

TEST_CASE("chord marks come out of markup and go back in", "[layout][chords]")
{
    using seventhslide::layout::ChordMark;
    using seventhslide::layout::put_chord_marks;
    using seventhslide::layout::take_chord_marks;

    SECTION("plain text")
    {
        const auto taken = take_chord_marks("Hal[C]le[D]lu[G]");
        CHECK(taken.markup == "Hallelu");
        CHECK(taken.marks == std::vector<ChordMark>{{3, "C"}, {5, "D"}, {7, "G"}});
        CHECK(put_chord_marks(taken.markup, taken.marks) == "Hal[C]le[D]lu[G]");
    }

    SECTION("markup without chords is left as it is")
    {
        const auto taken = take_chord_marks("<b>Amazing</b>  grace");
        CHECK(taken.markup == "<b>Amazing</b>  grace");
        CHECK(taken.marks.empty());
        CHECK(put_chord_marks("<b>Amazing</b>  grace", {}) == "<b>Amazing</b>  grace");
    }

    SECTION("styled runs keep their style and offsets skip the tags")
    {
        const auto taken = take_chord_marks("[G]<b>Amazing</b> [D]grace");
        CHECK(taken.markup == "<b>Amazing</b> grace");
        CHECK(taken.marks == std::vector<ChordMark>{{0, "G"}, {8, "D"}});
    }

    SECTION("line breaks do not count")
    {
        const auto taken = take_chord_marks("A[G]b\nc[D]");
        CHECK(taken.markup == "Ab\nc");
        CHECK(taken.marks == std::vector<ChordMark>{{1, "G"}, {3, "D"}});
        CHECK(put_chord_marks("Ab\n\nc", taken.marks) == "A[G]b\n\nc[D]");
    }

    SECTION("marks go in sorted, and past the end after the text")
    {
        CHECK(put_chord_marks("Lord", {{9, "G"}, {0, "Am7"}, {0, "D"}}) == "[Am7][D]Lord[G]");
        CHECK(put_chord_marks("", {{0, "G"}}) == "[G]");
    }
}

TEST_CASE("lyric_with_chords trims and collapses like lyric_without_chords",
          "[layout][chords]")
{
    using seventhslide::layout::lyric_with_chords;
    for (const char* raw : {"  [G] Amazing   [C]grace  ", "love[E/G#] for [A2] us,",
                            "I can[E]not give an a[Bsus]nswer.[E]", "[G] [D] [Em7]",
                            "<b>Bold</b>  [G]word", "no chords  here "}) {
        const std::string kept = lyric_with_chords(raw);
        CHECK(strip_chords(kept) == lyric_without_chords(raw));
        CHECK(seventhslide::layout::take_chord_marks(kept).marks.size()
              == seventhslide::layout::take_chord_marks(raw).marks.size());
    }
    CHECK(lyric_with_chords("  [G] Amazing   [C]grace  ") == "[G]Amazing [C]grace");
    CHECK(lyric_with_chords("love[E/G#] for [A2] us,") == "love[E/G#] for [A2]us,");
}

TEST_CASE("wrap_chord_items wraps whole words with their chords", "[layout][chords]")
{
    using seventhslide::layout::WrapRun;
    using seventhslide::layout::wrap_chord_items;
    // 40 px lyric characters are 20 px wide, 30 px (75%) chords' 15 px.
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::layout::FontStyle lyric;
    lyric.size_px = 40;
    const auto chord = seventhslide::layout::chord_font(lyric, {});
    auto rows = [&](std::string_view line, double width) {
        const auto parsed = parse_chord_line(line);
        return wrap_chord_items(parsed.items, lyric, chord, measurer, width);
    };

    SECTION("a line that fits is one row")
    {
        CHECK(rows("[G]Amazing [D]grace", 400) == std::vector<WrapRun>{{0, 3}});
    }

    SECTION("rows break between words and leave the spaces out")
    {
        // Amazing grace how | sweet
        CHECK(rows("[G]Amazing [D]grace how [C]sweet", 400)
              == std::vector<WrapRun>{{0, 5}, {6, 7}});
    }

    SECTION("chords that push the words along count in a row's width")
    {
        // "a b" is 60 px; Cmaj7 over a moves b to 90 px and Dm7 ends at 135.
        CHECK(rows("a b", 100) == std::vector<WrapRun>{{0, 3}});
        CHECK(rows("[Cmaj7]a [Dm7]b", 100) == std::vector<WrapRun>{{0, 1}, {2, 3}});
    }

    SECTION("a word split by chords stays whole where it fits")
    {
        // Hal 60, le 40, lu 40, jah 60: 200 px.
        CHECK(rows("Hal[C]le[G]lu[D]jah amen", 400) == std::vector<WrapRun>{{0, 6}});
        CHECK(rows("Hal[C]le[G]lu[D]jah amen", 200) == std::vector<WrapRun>{{0, 4}, {5, 6}});
    }

    SECTION("a word wider than the box breaks where its chords do")
    {
        CHECK(rows("Hal[C]le[G]lu[D]jah amen", 100)
              == std::vector<WrapRun>{{0, 2}, {2, 4}, {5, 6}});
    }

    SECTION("a chord alone before a word goes to the word's row")
    {
        // "one two" and F fit 200 px, "three" does not: F starts its row.
        CHECK(rows("[G]one two [F] three", 200) == std::vector<WrapRun>{{0, 3}, {4, 7}});
        // Chords alone at the end of a line still wrap among themselves.
        CHECK(rows("[G] [D] [Em] [C]", 60) == std::vector<WrapRun>{{0, 3}, {4, 7}});
    }

    SECTION("no items, no rows")
    {
        CHECK(rows("", 100).empty());
    }
}

TEST_CASE("chord_items_lyric reads a row's words back", "[layout][chords]")
{
    using seventhslide::layout::chord_items_lyric;
    const auto line = parse_chord_line("<b>[G]Amazing [D]grace</b> how [C]swe[G]et");
    const auto lyric = chord_items_lyric(line.items);
    CHECK(seventhslide::model::plain_text(lyric) == "Amazing grace how sweet");
    REQUIRE(lyric.size() == 2);
    CHECK(lyric[0].text == "Amazing grace");
    CHECK(lyric[0].style.bold);
    CHECK_FALSE(lyric[1].style.bold);
}

TEST_CASE("wrap_chord_line cuts a syllable wider than the box", "[layout][chords]")
{
    // 40 px lyric characters are 20 px wide: five to a 100 px row.
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::layout::FontStyle lyric;
    lyric.size_px = 40;
    const auto wrapped = seventhslide::layout::wrap_chord_line(
        parse_chord_line("[G]abcdefghijkl [D]mn"), lyric, {}, measurer, 100);
    std::vector<std::string> rows;
    std::vector<std::string> chords;
    for (const auto& row : wrapped.rows) {
        const auto part = seventhslide::layout::chord_line_part(wrapped.line, row);
        rows.push_back(seventhslide::model::plain_text(
            seventhslide::layout::chord_items_lyric(part.items)));
        for (const auto& item : part.items) {
            if (item.kind == ChordItemKind::Cell && item.cell.chord) {
                chords.push_back(*item.cell.chord);
            }
        }
    }
    CHECK(rows == std::vector<std::string>{"abcde", "fghij", "kl mn"});
    CHECK(chords == std::vector<std::string>{"G", "D"});
    CHECK_FALSE(wrapped.continues_word(0));
    CHECK(wrapped.continues_word(1));
    CHECK(wrapped.continues_word(2));
}

TEST_CASE("chord_items_lyric takes one space between words, chords alone or not",
          "[layout][chords]")
{
    const auto line = parse_chord_line("a [G] [D] b");
    CHECK(seventhslide::model::plain_text(seventhslide::layout::chord_items_lyric(line.items))
          == "a b");
}

TEST_CASE("chord markers are read and moved, and other brackets left alone", "[layout][chords]")
{
    using seventhslide::layout::chords_in;
    using seventhslide::layout::transpose_lyrics;
    using seventhslide::music::Spelling;
    using seventhslide::music::Transposition;
    const auto in_g = seventhslide::music::parse_key("G");

    const auto chords = chords_in("---[Verse:1]---\n[G]Amazing [D/F#]grace [break] [N.C.]x [---]\n[Em");
    REQUIRE(chords.size() == 2);
    CHECK(seventhslide::music::chord_text(chords[0]) == "G");
    CHECK(seventhslide::music::chord_text(chords[1]) == "D/F#");

    const Transposition up_two{2, in_g, Spelling::Auto};
    CHECK(transpose_lyrics("<b>[G]Amazing</b> [D/F#]grace [break] [N.C.]how [Em", up_two)
          == "<b>[A]Amazing</b> [E/G#]grace [break] [N.C.]how [Em");
    CHECK(transpose_lyrics("No chords here", up_two) == "No chords here");
    CHECK(transpose_lyrics("[G]Sweet", {0, in_g, Spelling::Flats}) == "[G]Sweet");
    CHECK(transpose_lyrics("[G]Sweet", {12, in_g, Spelling::Auto}) == "[G]Sweet");
}

TEST_CASE("A change of key is moved, and the chords after it are moved from it",
          "[layout][chords]")
{
    using seventhslide::layout::transpose_lyrics;
    using seventhslide::layout::without_key_changes;
    using seventhslide::music::key_change_named;
    using seventhslide::music::parse_key;
    using seventhslide::music::Spelling;

    CHECK(key_change_named("=G") == parse_key("G"));
    CHECK(key_change_named("=F#m") == parse_key("F#m"));
    CHECK(key_change_named(" = Bb ") == parse_key("Bb"));
    CHECK_FALSE(key_change_named("G"));
    CHECK_FALSE(key_change_named("="));
    CHECK_FALSE(key_change_named("=x"));
    CHECK_FALSE(key_change_named(""));
    CHECK(seventhslide::music::key_change_text(parse_key("F#m").value_or(seventhslide::music::Key{})) == "=F#m");

    // F up 1 named F#: D, the sixth of F, is D#. From a change to G (up 1:
    // A-flat), D is the fifth, so E-flat.
    const seventhslide::music::Transposition f_up{1, parse_key("F"), Spelling::Sharps};
    CHECK(transpose_lyrics("[F]One [D]two", f_up) == "[F#]One [D#]two");
    CHECK(transpose_lyrics("[F]One [=G][D]two", f_up) == "[F#]One [=Ab][Eb]two");
    // What names no key is left as it is, and changes nothing.
    CHECK(transpose_lyrics("[=x][D]two", f_up) == "[=x][D#]two");
    // Not moved: as it was.
    CHECK(transpose_lyrics("[=G][D]two", {0, parse_key("F"), Spelling::Auto}) == "[=G][D]two");

    // Through the lyrics as written, into later sections, until the next.
    CHECK(transpose_lyrics("---[Verse:1]---\n[F]One [D]two\n"
                           "---[Chorus:1]---\n[=G]\n[D]Up\n"
                           "---[Verse:2]---\n[D]Still\n[=F][D]back",
                           f_up)
          == "---[Verse:1]---\n[F#]One [D#]two\n"
             "---[Chorus:1]---\n[=Ab]\n[Eb]Up\n"
             "---[Verse:2]---\n[Eb]Still\n[=F#][D#]back");
    CHECK(transpose_lyrics("[=G][D]x", {0, parse_key("F"), Spelling::Auto}) == "[=G][D]x");

    // Part way through a line, a word even, and with Windows line ends.
    CHECK(transpose_lyrics("[F]Glo[=G]ry [D]be\r\n[ =F]\r\n[D]x", f_up)
          == "[F#]Glo[=Ab]ry [Eb]be\r\n[=F#]\r\n[D#]x");

    // The slides leave them out; everything else in brackets stays.
    CHECK(without_key_changes("[=G][D]Up [=x]high [break]") == "[D]Up [=x]high [break]");
    CHECK(without_key_changes("[F]Glo[=G]ry") == "[F]Glory");
    CHECK(without_key_changes("[ =G]").empty());
    CHECK(without_key_changes("[=G]").empty());
}

namespace {

// Each chord function as it reads a mark when every '[' searches for its own
// ']': written out here, one character at a time, to hold the functions to
// the one rule (``music::for_each_chord_mark``) on any text at all.
namespace reference {

namespace layout = seventhslide::layout;
namespace model = seventhslide::model;
namespace music = seventhslide::music;
namespace util = seventhslide::util;

bool has_chords(std::string_view text)
{
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '[' && text.find(']', i + 1) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

std::string strip_chords(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '[') {
            const auto end = text.find(']', i + 1);
            if (end != std::string_view::npos) {
                i = end + 1;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

std::vector<std::string> chord_texts_in(std::string_view text)
{
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '[') {
            const auto end = text.find(']', i + 1);
            if (end != std::string_view::npos) {
                if (const auto chord = music::parse_chord(text.substr(i + 1, end - i - 1))) {
                    out.push_back(music::chord_text(*chord));
                }
                i = end + 1;
                continue;
            }
        }
        ++i;
    }
    return out;
}

std::string without_key_changes(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '[') {
            const auto close = text.find(']', i + 1);
            if (close != std::string_view::npos && music::key_change_named(text.substr(i + 1, close - i - 1))) {
                i = close + 1;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

std::string transpose_lyrics(std::string_view lyrics, const music::Transposition& t)
{
    if (music::pitch_mod(t.semitones) == 0) {
        return std::string(lyrics);
    }
    auto moving = t;
    std::string out;
    std::size_t at = 0;
    while (at <= lyrics.size()) {
        const auto end = lyrics.find('\n', at);
        const auto line = lyrics.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        if (seventhslide::parse::is_verse_header(line)) {
            out += line;
        } else {
            for (std::size_t i = 0; i < line.size();) {
                if (line[i] == '[') {
                    const auto close = line.find(']', i + 1);
                    if (close != std::string_view::npos) {
                        const auto marker = line.substr(i + 1, close - i - 1);
                        out += '[';
                        if (const auto key = music::key_change_named(marker)) {
                            out += music::key_change_text(music::transposed_key(*key, moving.semitones, moving.spelling));
                            moving.written = key;
                        } else {
                            out += music::transpose_chord_text(marker, moving);
                        }
                        out += ']';
                        i = close + 1;
                        continue;
                    }
                }
                out.push_back(line[i]);
                ++i;
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        out += '\n';
        at = end + 1;
    }
    return out;
}

layout::ChordMarks take_chord_marks(std::string_view markup)
{
    layout::ChordMarks out;
    out.markup = std::string(markup);
    if (!has_chords(markup)) {
        return out;
    }
    auto lines = model::parse_markup_lines(markup);
    std::size_t plain = 0;
    for (auto& line : lines) {
        for (auto& span : line) {
            const std::string& text = span.text;
            std::string kept;
            for (std::size_t i = 0; i < text.size();) {
                if (text[i] == '[') {
                    const auto end = text.find(']', i + 1);
                    if (end != std::string::npos) {
                        out.marks.push_back({plain + kept.size(), text.substr(i + 1, end - i - 1)});
                        i = end + 1;
                        continue;
                    }
                }
                kept.push_back(text[i]);
                ++i;
            }
            plain += kept.size();
            span.text = std::move(kept);
        }
        std::erase_if(line, [](const model::TextSpan& span) { return span.text.empty(); });
    }
    if (!out.marks.empty()) {
        out.markup = model::format_markup_lines(lines);
    }
    return out;
}

layout::ChordLine parse_chord_line(std::string_view line)
{
    const auto spans = model::parse_inline_markup(line);
    std::string text;
    std::vector<std::size_t> span_of;
    for (std::size_t k = 0; k < spans.size(); ++k) {
        text += spans[k].text;
        span_of.insert(span_of.end(), spans[k].text.size(), k);
    }
    static const model::TextStyle k_plain;
    auto style_at = [&](std::size_t i) -> const model::TextStyle& {
        return i < span_of.size() ? spans[span_of[i]].style : k_plain;
    };
    layout::ChordLine result;
    std::optional<std::string> pending_chord;
    auto emit = [&](std::string syllable, const model::TextStyle& style) {
        layout::ChordCell cell;
        cell.syllable = std::move(syllable);
        cell.style = style;
        if (pending_chord) {
            cell.chord = music::chord_label(*pending_chord);
        }
        result.items.push_back(layout::ChordLineItem::make_cell(std::move(cell)));
        pending_chord.reset();
    };
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '[') {
            const auto end = text.find(']', i + 1);
            if (end != std::string::npos) {
                if (pending_chord) {
                    emit("", style_at(i));
                }
                pending_chord = text.substr(i + 1, end - (i + 1));
                i = end + 1;
                continue;
            }
            emit("[", style_at(i));
            ++i;
            continue;
        }
        if (util::is_space(text[i])) {
            std::size_t j = i + 1;
            while (j < text.size() && util::is_space(text[j])) {
                ++j;
            }
            if (pending_chord) {
                emit("", style_at(i));
            }
            result.items.push_back(layout::ChordLineItem::space());
            i = j;
            continue;
        }
        std::size_t j = i + 1;
        while (j < text.size() && text[j] != '[' && !util::is_space(text[j]) && span_of[j] == span_of[i]) {
            ++j;
        }
        emit(text.substr(i, j - i), style_at(i));
        i = j;
    }
    if (pending_chord) {
        emit("", text.empty() ? k_plain : style_at(text.size() - 1));
    }
    while (!result.items.empty() && result.items.front().kind == ChordItemKind::Space) {
        result.items.erase(result.items.begin());
    }
    while (!result.items.empty() && result.items.back().kind == ChordItemKind::Space) {
        result.items.pop_back();
    }
    return result;
}

}  // namespace reference

/// Text made of pieces that chord marks, changes of key, markup and section
/// headers are written with, in any order.
class ChordTextMaker {
public:
    std::string next()
    {
        static constexpr std::array<std::string_view, 34> k_pieces{
            "[", "]", "[[", "]]", "[=G]", "[ =Bb ]", "[=", "[=F#m]", "[G]", "[Am7]", "[C/E]", "[x]", "[]",
            "G", "a", "word", "=", "#", " ", "  ", "\t", "\r", "\n", "<b>", "</b>", "<i>", "</i>",
            "&lt;", "&amp;", "\xC3\xA9", "---[Verse:1]---", "---[", "]---", "-"};
        std::uniform_int_distribution<std::size_t> length(0, 24);
        std::uniform_int_distribution<std::size_t> piece(0, k_pieces.size() - 1);
        std::string out;
        for (std::size_t n = length(random_); n > 0; --n) {
            out += k_pieces[piece(random_)];
        }
        return out;
    }

private:
    std::mt19937 random_{20261201};
};

}  // namespace

TEST_CASE("Every chord function reads a mark as an opening bracket and the first closing one after it",
          "[layout][chords]")
{
    using seventhslide::music::Spelling;
    using seventhslide::music::Transposition;
    namespace layout = seventhslide::layout;

    const std::array<Transposition, 4> moves{
        Transposition{2, std::nullopt, Spelling::Auto},
        Transposition{-3, seventhslide::music::parse_key("G"), Spelling::Flats},
        Transposition{6, seventhslide::music::parse_key("Eb"), Spelling::Sharps},
        Transposition{0, std::nullopt, Spelling::Auto},
    };
    ChordTextMaker maker;
    for (int n = 0; n < 20000; ++n) {
        const auto text = maker.next();
        INFO(text);
        REQUIRE(layout::has_chords(text) == reference::has_chords(text));
        REQUIRE(layout::strip_chords(text) == reference::strip_chords(text));
        std::vector<std::string> chords;
        for (const auto& chord : layout::chords_in(text)) {
            chords.push_back(seventhslide::music::chord_text(chord));
        }
        REQUIRE(chords == reference::chord_texts_in(text));
        REQUIRE(layout::without_key_changes(text) == reference::without_key_changes(text));
        REQUIRE(layout::take_chord_marks(text) == reference::take_chord_marks(text));
        REQUIRE(layout::parse_chord_line(text) == reference::parse_chord_line(text));
        for (const auto& move : moves) {
            REQUIRE(layout::transpose_lyrics(text, move) == reference::transpose_lyrics(text, move));
        }
    }
}
