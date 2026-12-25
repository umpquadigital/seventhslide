#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/editor.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/scene/freeform_convert.hpp>

#include "freeform_test_helpers.hpp"
#include "theme_test_helpers.hpp"
#include "scene_test_helpers.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using seventhslide::freeform::Cue;
using seventhslide::freeform::Document;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::layout::ChordMark;
using seventhslide::test::compiled_box;
using seventhslide::test::editor_of;
using seventhslide::test::linked_box;
using seventhslide::test::linked_doc;
using seventhslide::test::painted_lines;
using seventhslide::test::plain_lines;

namespace {

/// Two slides, a cue each; slide one's box shows the follow cue.
Document chord_doc()
{
    auto doc = linked_doc({"Amazing [G]grace", "How [D]sweet the [G]sound"}, {0, 1});
    doc.decks.front().slides[0].objects[0].show_upcoming = true;
    return doc;
}

/// The Freeform document saved from ``in`` as ``built``, named for its song.
[[nodiscard]] Document saved_from(const seventhslide::build::SlideBuildInput& in,
                                  const seventhslide::build::SlideBuildResult& built,
                                  ApproxTextMeasurer& measurer)
{
    return seventhslide::scene::document_from_build(built, in.outputs, measurer,
                                                    {.name = in.song.title});
}

[[nodiscard]] Document saved_from(const seventhslide::build::SlideBuildInput& in,
                                  ApproxTextMeasurer& measurer)
{
    return saved_from(in, seventhslide::build::build_slides(in, measurer), measurer);
}

[[nodiscard]] seventhslide::model::OutputConfig output_of(const char* id, nlohmann::json look)
{
    seventhslide::model::OutputConfig out{.id = id, .name = id};
    look["font_family"] = "X";
    seventhslide::test::set_look(out, look);
    return out;
}

[[nodiscard]] seventhslide::build::SlideBuildInput song_on(
    std::string lyrics, std::vector<seventhslide::model::OutputConfig> outputs)
{
    auto in = seventhslide::test::song_input(std::move(lyrics), "t1 v1 v2", std::move(outputs));
    in.song.title = "Song";
    return in;
}

/// The linked box of the slide deck ``deck`` ends on, compiled.
[[nodiscard]] seventhslide::layout::OverlayBox last_box(const Document& doc, std::size_t deck,
                                                        ApproxTextMeasurer& measurer)
{
    const auto& of = doc.decks[deck];
    return compiled_box(doc, of, of.line_to_slide.back(), measurer);
}

} // namespace

TEST_CASE("A linked box shows its cues' chords only when it shows chords", "[freeform][chords]")
{
    ApproxTextMeasurer measurer;
    auto doc = chord_doc();
    const auto& deck = doc.decks.front();

    auto box = compiled_box(doc, deck, 0, measurer);
    CHECK_FALSE(box.show_chords);
    CHECK(plain_lines(box) == std::vector<std::string>{"Amazing grace", "How sweet the sound"});

    doc.decks.front().slides[0].objects[0].show_chords = true;
    box = compiled_box(doc, deck, 0, measurer);
    CHECK(box.show_chords);
    CHECK(plain_lines(box)
          == std::vector<std::string>{"Amazing [G]grace", "How [D]sweet the [G]sound"});
    // Laid out, the chords sit over their words, the follow cue's too.
    const auto laid = seventhslide::layout::lay_out_overlay(box, measurer);
    REQUIRE(laid.rows.size() == 2);
    REQUIRE(laid.rows[0].chords.size() == 1);
    CHECK(laid.rows[0].chords[0].text == "G");
    REQUIRE(laid.rows[1].chords.size() == 2);
    CHECK(laid.rows[1].chords[0].text == "D");

    // The line list reads words only.
    const auto compiled = seventhslide::freeform::compile(doc, &measurer);
    CHECK(compiled.lines == std::vector<std::string>{"Amazing grace", "How sweet the sound"});
}

TEST_CASE("A box's styling still fits a cue whose chords change", "[freeform][chords]")
{
    auto doc = chord_doc();
    auto& obj = doc.decks.front().slides[0].objects[0];
    obj.cue_overlays["c1"] = "<b>Amazing</b> grace";
    const auto& deck = doc.decks.front();
    CHECK(seventhslide::freeform::effective_cue_markup(deck, obj, doc.cues[0])
          == "<b>Amazing</b> grace");

    const Cue before = doc.cues[0];
    doc.cues[0].text = "[C]Amazing [G]grace";
    seventhslide::freeform::carry_cue_overlays(doc, before, doc.cues[0]);
    CHECK(obj.cue_overlays.at("c1") == "<b>Amazing</b> grace");
    CHECK(seventhslide::layout::put_chord_marks(
              seventhslide::freeform::effective_cue_markup(deck, obj, doc.cues[0]),
              seventhslide::freeform::cue_display_chords(deck, doc.cues[0]))
          == "<b>[C]Amazing</b> [G]grace");
}

TEST_CASE("Editing a linked box shows the follow cues and their chords", "[freeform][chords]")
{
    ApproxTextMeasurer measurer;
    const auto doc = chord_doc();
    const auto& deck = doc.decks.front();
    const auto edit = seventhslide::freeform::linked_edit(doc, deck, 0, deck.slides[0].objects[0],
                                                          measurer);
    CHECK(edit.first_cue == 0);
    CHECK(edit.owned == 1);
    CHECK(edit.upcoming == 1);
    CHECK(edit.chords
          == std::vector<std::vector<ChordMark>>{{{8, "G"}}, {{4, "D"}, {14, "G"}}});
    const auto lines = seventhslide::model::parse_markup_lines(edit.markup);
    REQUIRE(lines.size() == 2);
    CHECK(seventhslide::model::plain_text(lines[0]) == "Amazing grace");
    CHECK(seventhslide::model::plain_text(lines[1]) == "How sweet the sound");
    // The follow cue is in the upcoming style.
    CHECK(lines[1].front().style.color == seventhslide::freeform::k_default_upcoming_color);
}

TEST_CASE("Editing a linked box changes its cues' chords in one step", "[freeform][chords]")
{
    ApproxTextMeasurer measurer;
    auto ed = editor_of(chord_doc());
    ed.select("t1");
    REQUIRE(ed.selected_item() != nullptr);
    const auto edit = seventhslide::freeform::linked_edit(
        ed.document(), *ed.current_deck(), ed.slide_index(), *ed.selected_item(), measurer);

    CHECK(ed.linked_edit_allowed("Amazing grace\nHow sweet the sound", 1));
    CHECK(ed.linked_edit_allowed("Amazing \ngrace\n\nHow sweet the sound", 1));
    CHECK_FALSE(ed.linked_edit_allowed("Amazing grace\nHow sweet the soun", 1));
    CHECK_FALSE(ed.linked_edit_allowed("Amazing gracf\nHow sweet the sound", 1));

    // Bold on the slide's own cue; chords on it and on the follow cue.
    const std::string markup = "<b>Amazing</b> grace\n" + std::string("How sweet the sound");
    REQUIRE(ed.set_linked_edit(markup, edit.upcoming, {{{0, "C"}, {8, "G"}}, {{0, "F"}}}));
    CHECK(ed.document().cues[0].text == "[C]Amazing [G]grace");
    CHECK(ed.document().cues[1].text == "[F]How sweet the sound");
    CHECK(ed.selected_item()->cue_overlays.at("c1") == "<b>Amazing</b> grace");

    // The same again changes nothing and records nothing.
    REQUIRE(ed.set_linked_edit(markup, edit.upcoming, {{{0, "C"}, {8, "G"}}, {{0, "F"}}}));
    REQUIRE(ed.undo());
    CHECK(ed.document().cues[0].text == "Amazing [G]grace");
    CHECK(ed.document().cues[1].text == "How [D]sweet the [G]sound");
    CHECK(ed.selected_item()->cue_overlays.empty());
}

TEST_CASE("A cue's chords stay on their words as the words are changed", "[freeform][chords]")
{
    using seventhslide::layout::reword_under_chords;
    const std::string line = "[G]Amazing [C]grace how [D]sweet[A]";
    // The same words again: the text as it is, tags and all.
    CHECK(reword_under_chords("<b>[G]Amazing</b> grace", "<b>Amazing</b> grace") == "<b>[G]Amazing</b> grace");
    // A letter put right, a word put in, one taken out.
    CHECK(reword_under_chords(line, "Amazing Grace how sweet") == "[G]Amazing [C]Grace how [D]sweet[A]");
    CHECK(reword_under_chords(line, "Amazing free grace how sweet")
          == "[G]Amazing free [C]grace how [D]sweet[A]");
    CHECK(reword_under_chords("[G]Amazing [C]grace", "Such amazing grace") == "[G]Such amazing [C]grace");
    CHECK(reword_under_chords(line, "Amazing how sweet") == "[G]Amazing how [D]sweet[A]");
    // Every word another: each chord on the word in its place, at the same letter.
    CHECK(reword_under_chords("O[G]h ha[C]ppy day", "My dear") == "M[G]y de[C]ar");
    CHECK(reword_under_chords("[G]h\xC3\xA9 [C]a", "[G]h\xC3\xA8 a") == "[G]h\xC3\xA8 [C]a");
    // Chords typed among the words are added, in place of one there.
    CHECK(reword_under_chords(line, "[Em]Amazing grace [F]how sweet")
          == "[Em]Amazing [C]grace [F]how [D]sweet[A]");
    // Chords alone are typed over whole.
    CHECK(reword_under_chords("[G] [C]", "[G] [D]") == "[G] [D]");
    CHECK(reword_under_chords("plain", "words") == "words");

    auto ed = editor_of(chord_doc());
    ed.select_cue(1);
    REQUIRE(ed.reword_cue("How sweet a sound"));
    CHECK(ed.document().cues[1].text == "How [D]sweet a [G]sound");
}

TEST_CASE("Restyling a linked box without its chords leaves them on their cues", "[freeform][chords]")
{
    auto ed = editor_of(chord_doc());
    ed.select("t1");
    const auto cues = ed.document().cues;
    REQUIRE(ed.set_linked_edit("<b>Amazing</b> grace", 0, {}));
    CHECK(ed.selected_item()->cue_overlays.at("c1") == "<b>Amazing</b> grace");
    CHECK(ed.document().cues == cues);
}

TEST_CASE("Save as Freeform keeps a song's chords", "[freeform][chords][convert]")
{
    ApproxTextMeasurer measurer;
    seventhslide::model::OutputConfig stage{.id = "out-stage", .name = "Stage"};
    seventhslide::test::set_look(stage, {{"show_chords", true}, {"chord_size_pct", 90}});
    auto in = seventhslide::test::song_input(
        "---[Verse:1]---\nHow[E2] deep the Father's[F#m7] love\nNo chords here", "t1 v1", {stage});
    in.song.title = "How Deep";

    const auto doc = saved_from(in, measurer);
    CHECK(std::ranges::find(doc.cues, "How[E2] deep the Father's[F#m7] love", &Cue::text)
          != doc.cues.end());
    CHECK(std::ranges::find(doc.cues, "No chords here", &Cue::text) != doc.cues.end());

    // The stage's lyric box shows them, in its theme's style.
    const auto& box = linked_box(doc.decks.front().slides.back());
    CHECK(box.show_chords);
    CHECK(box.chords.size_pct == 90);
}

TEST_CASE("Save as Freeform keeps the chords of a line split to fit", "[freeform][chords][convert]")
{
    // Four rows of chords over words in a box two rows high: the line is
    // played in two parts, and each part's cue keeps its own chords.
    ApproxTextMeasurer measurer;
    seventhslide::model::OutputConfig stage{.id = "out-stage", .name = "Stage"};
    seventhslide::test::set_look(stage, {{"show_chords", true},
                                         {"font_family", "X"},
                                         {"font_size", 40},
                                         {"width_px", 400},
                                         {"height_px", 160}});
    auto in = seventhslide::test::song_input(
        "---[Verse:1]---\n[G]Amazing [D]grace how [C]sweet the [G]sound that "
        "[D]saved a wretch like [G]me",
        "t1 v1", {stage});
    in.song.title = "Amazing Grace";

    const auto doc = saved_from(in, measurer);
    CHECK(std::ranges::find(doc.cues, "[G]Amazing [D]grace how [C]sweet the [G]sound that",
                            &Cue::text)
          != doc.cues.end());
    CHECK(std::ranges::find(doc.cues, "[D]saved a wretch like [G]me", &Cue::text)
          != doc.cues.end());
}

TEST_CASE("Save as Freeform reads a word cut across rows back whole",
          "[freeform][chords][convert]")
{
    // 40 px characters are 20 px wide: "Hallelujah" takes two rows of a 100 px box.
    ApproxTextMeasurer measurer;
    for (const bool chords : {false, true}) {
        INFO("chords " << chords);
        seventhslide::model::OutputConfig out{.id = "out", .name = "Out"};
        seventhslide::test::set_look(out, {{"show_chords", chords},
                                           {"font_family", "X"},
                                           {"font_size", 40},
                                           {"width_px", 100},
                                           {"height_px", 1000}});
        auto in = seventhslide::test::song_input("---[Verse:1]---\n[G]Hallelujah amen", "t1 v1",
                                                 {out});
        in.song.title = "Song";
        const auto doc = saved_from(in, measurer);
        CHECK(linked_box(doc.decks.front().slides.back()).text == "Hallelujah amen");
    }
}

TEST_CASE("Save as Freeform keeps the space beside a chord alone at a row's edge",
          "[freeform][chords][convert]")
{
    // 40 px characters are 20 px wide: five to a row of a 100 px box, less
    // where a chord reaches past them.
    const auto [lyrics, words] = GENERATE(table<std::string, std::string>({
        {"Jesus[G] came", "Jesus came"},
        {"the [G][D]heart", "the heart"},
        {"word [G][D]heart", "word heart"},
        {"Halle[G][D]lujah", "Hallelujah"},
    }));
    CAPTURE(lyrics);
    ApproxTextMeasurer measurer;
    seventhslide::model::OutputConfig out{.id = "out", .name = "Out"};
    seventhslide::test::set_look(out, {{"show_chords", true},
                                       {"font_family", "X"},
                                       {"font_size", 40},
                                       {"width_px", 100},
                                       {"height_px", 1000}});
    auto in = seventhslide::test::song_input("---[Verse:1]---\n" + lyrics, "t1 v1", {out});
    in.song.title = "Song";
    const auto doc = saved_from(in, measurer);
    CHECK(linked_box(doc.decks.front().slides.back()).text == words);
}

TEST_CASE("Save as Freeform keeps the active line's size with no line following it",
          "[freeform][convert][follow]")
{
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\nOne line alone",
                            {output_of("out", {{"font_size", 54},
                                               {"follow_lines", 1},
                                               {"active_line", {{"size", 80}}},
                                               {"highlight_color", "#ff0000"}})});
    const auto doc = saved_from(in, measurer);
    const auto& box = linked_box(doc.decks[0].slides.back());
    CHECK(box.font_size == 80);
    CHECK(box.font_color == "#ff0000");
    CHECK(box.upcoming_font_size == 54);
}

TEST_CASE("A following line keeps its exact size in a linked box", "[freeform][follow]")
{
    // 36 px under a 54 px box is 66.67%: not a whole percent.
    ApproxTextMeasurer measurer;
    auto doc = chord_doc();
    auto& deck = doc.decks.front();
    auto& box = deck.slides[0].objects[0];
    box.font_size = 54;
    box.upcoming_font_size = 36;
    box.line_height = 1.0;
    const auto compiled = compiled_box(doc, deck, 0, measurer);
    const auto laid = seventhslide::layout::lay_out_overlay(compiled, measurer);
    REQUIRE(laid.rows.size() == 2);
    CHECK(laid.rows[0].height == 54.0);
    CHECK(laid.rows[1].height == 36.0);
    CHECK(laid.rows[1].runs.front().style.size_px == 36.0);
}

TEST_CASE("Cues keep their slides when a screen hides a row", "[freeform][convert]")
{
    // The main screen hides the line of chords, so it has one line fewer than
    // the song has rows: cues are counted in rows, not in its lines.
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\nFirst\n[G] [D]\nSecond\nThird",
                            {output_of("stage", {{"show_chords", true}, {"max_lines", 1}}),
                             output_of("main", {{"height_px", 60}, {"font_size", 40}})});
    const auto built = seventhslide::build::build_slides(in, measurer);
    const auto doc = saved_from(in, built, measurer);
    const auto& deck = doc.decks[1];
    const auto& rows = built.player.all_lines;
    REQUIRE(deck.line_to_slide.size() == rows.size());
    for (std::size_t c = 0; c < rows.size(); ++c) {
        if (rows[c].empty()) {
            continue;  // the chords' own row
        }
        INFO("row " << c << ": " << rows[c]);
        const auto shown = plain_lines(compiled_box(doc, deck, deck.line_to_slide[c], measurer));
        CHECK(std::ranges::find(shown, rows[c]) != shown.end());
    }
}

TEST_CASE("A line one screen splits and another shows whole wraps as one on the other",
          "[freeform][convert]")
{
    // 40 px characters are 20 px wide. The narrow box splits the line in two;
    // the wide one shows it whole, on rows the split does not decide.
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\naaaaaaaa bbbbbbbb cccccccc dddddddd eeeeeeee",
                            {output_of("narrow", {{"font_size", 40},
                                                  {"width_px", 400},
                                                  {"height_px", 100}}),
                             output_of("wide", {{"font_size", 40},
                                                {"width_px", 800},
                                                {"height_px", 900}})});
    const auto built = seventhslide::build::build_slides(in, measurer);
    // The title's line, and the song's: in parts on one, whole on the other.
    REQUIRE(built.outputs[0].layout.lines.size() > 2);
    REQUIRE(built.outputs[1].layout.lines.size() == 2);
    const auto doc = saved_from(in, built, measurer);
    CHECK(doc.decks[0].cue_flow.empty());
    CHECK_FALSE(doc.decks[1].cue_flow.empty());

    const auto& deck = doc.decks[1];
    const auto box = last_box(doc, 1, measurer);
    REQUIRE(box.lines.size() == 1);
    CHECK(seventhslide::model::plain_text(box.lines[0])
          == "aaaaaaaa bbbbbbbb cccccccc dddddddd eeeeeeee");

    // It lasts: a saved document reads back the same.
    CHECK(Document::from_json(doc.to_json()).decks[1].cue_flow == deck.cue_flow);
}

TEST_CASE("Chords with no words are nothing to a linked box that hides chords",
          "[freeform][convert]")
{
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\nFirst\n[G] [D]\nSecond",
                            {output_of("stage", {{"show_chords", true}}),
                             output_of("main", {{"font_size", 40}})});
    const auto doc = saved_from(in, measurer);
    const auto box = last_box(doc, 1, measurer);
    CHECK(plain_lines(box) == std::vector<std::string>{"First", "Second"});
}

TEST_CASE("Save as Freeform keeps a song's verse gap and balanced breaks", "[freeform][convert]")
{
    ApproxTextMeasurer measurer;

    SECTION("the room between verses, when both are shown")
    {
        const auto in = song_on("---[Verse:1]---\nOne\n---[Verse:2]---\nTwo",
                                {output_of("out", {{"font_size", 40},
                                                   {"fluid_slides", true},
                                                   {"verse_gap", 30}})});
        const auto doc = saved_from(in, measurer);
        const auto box = last_box(doc, 0, measurer);
        const auto laid = seventhslide::layout::lay_out_overlay(box, measurer);
        REQUIRE(laid.rows.size() == 2);
        CHECK(laid.rows[1].y == 48.0 + 30.0);
        CHECK(laid.height == 48.0 + 30.0 + 48.0);
    }

    SECTION("the breaks balancing chose")
    {
        // 20 px characters: plain wrapping in 500 px puts five words on the
        // first row and one on the second; balancing makes it three and three.
        const auto in = song_on("---[Verse:1]---\naaaa bbbb cccc dddd eeee ffff",
                                {output_of("out", {{"font_size", 40},
                                                   {"width_px", 500},
                                                   {"height_px", 900},
                                                   {"balance_wrapped_lines", true},
                                                   {"balance_wrapped_strength", 100}})});
        const auto doc = saved_from(in, measurer);
        const auto box = last_box(doc, 0, measurer);
        const auto laid = seventhslide::layout::lay_out_overlay(box, measurer);
        REQUIRE(laid.rows.size() == 2);
        CHECK(laid.rows[0].width == laid.rows[1].width);
        CHECK(doc.cues.back().text == "aaaa bbbb cccc dddd eeee ffff");
    }
}

TEST_CASE("A row of chords alone inside a line leaves the words' space alone",
          "[freeform][convert]")
{
    // The stage cuts the word's run of chords into rows, the first with no
    // syllable under it. The main screen hides chords and shows the line whole.
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\nfoo [A][B][C][D][E][F][G][A][B][C][D][E][F][G]bar",
                            {output_of("stage", {{"show_chords", true},
                                                 {"font_size", 40},
                                                 {"width_px", 400},
                                                 {"height_px", 100}}),
                             output_of("main", {{"font_size", 40},
                                                {"width_px", 1600},
                                                {"height_px", 900}})});
    const auto built = seventhslide::build::build_slides(in, measurer);
    REQUIRE(std::ranges::find(built.player.all_lines, "") != built.player.all_lines.end());
    const auto doc = saved_from(in, built, measurer);
    const auto& deck = doc.decks[1];
    const int slide = deck.line_to_slide.back();
    const auto box = last_box(doc, 1, measurer);
    CHECK(plain_lines(box) == std::vector<std::string>{"foo bar"});
    CHECK(seventhslide::freeform::linked_snapshot_markup(
              doc, deck, slide, linked_box(deck.slides[static_cast<std::size_t>(slide)]))
          == "foo bar");
}

TEST_CASE("A line cut for one screen reads as the song's on another that shows its chords",
          "[freeform][convert]")
{
    // A line of chords alone, a run of them over a word, and one after the last.
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\n"
                            "[Gmaj7] [Dsus2/F#] [Em7] [Cadd9] [Gmaj7] [Dsus2/F#] [Em7] [Cadd9]\n"
                            "foo [Gmaj7][Dsus2/F#][Em7][Cadd9][Gmaj7][Dsus2/F#]bar\n"
                            "aaaaaaaa bbbbbbbb cccccccc[Dsus2/F#]",
                            {output_of("stage", {{"show_chords", true},
                                                 {"font_size", 40},
                                                 {"width_px", 200},
                                                 {"height_px", 100}}),
                             output_of("main", {{"show_chords", true},
                                                {"font_size", 40},
                                                {"width_px", 1800},
                                                {"height_px", 900}})});
    const auto built = seventhslide::build::build_slides(in, measurer);
    REQUIRE(std::ranges::find(built.player.all_lines, "") != built.player.all_lines.end());
    const auto doc = saved_from(in, built, measurer);
    const auto merged = painted_lines(doc, 1, measurer);
    int lines_with_chords = 0;
    for (const auto& line : built.outputs[1].layout.lines) {
        if (!line.chord_text.empty()) {
            ++lines_with_chords;
            INFO(line.chord_text);
            CHECK(std::ranges::find(merged, line.chord_text) != merged.end());
        }
    }
    CHECK(lines_with_chords == 3);
}

TEST_CASE("Editing a box whose cues run on keeps them one line", "[freeform][convert]")
{
    ApproxTextMeasurer measurer;
    const auto in = song_on("---[Verse:1]---\naaaaaaaa bbbbbbbb cccccccc dddddddd eeeeeeee",
                            {output_of("narrow", {{"font_size", 40},
                                                  {"width_px", 400},
                                                  {"height_px", 100}}),
                             output_of("wide", {{"font_size", 40},
                                                {"width_px", 800},
                                                {"height_px", 900}})});
    const auto saved = saved_from(in, measurer);
    const auto slide = saved.decks[1].line_to_slide.back();
    auto ed = editor_of(saved, saved.decks[1].output_id);
    ed.select_slide(slide);
    ed.select(linked_box(saved.decks[1].slides[static_cast<std::size_t>(slide)]).id);
    REQUIRE(ed.selected_item() != nullptr);

    // The editor shows the one line the box paints; saving that changes nothing.
    const auto edit = seventhslide::freeform::linked_edit(ed.document(), *ed.current_deck(), slide,
                                                          *ed.selected_item(), measurer);
    CHECK(edit.markup == "aaaaaaaa bbbbbbbb cccccccc dddddddd eeeeeeee");
    REQUIRE(ed.set_linked_edit(edit.markup, edit.upcoming, edit.chords));
    CHECK(ed.selected_item()->cue_overlays.empty());
    const auto box = compiled_box(ed.document(), *ed.current_deck(), slide, measurer);
    CHECK(plain_lines(box)
          == std::vector<std::string>{"aaaaaaaa bbbbbbbb cccccccc dddddddd eeeeeeee"});
}

TEST_CASE("A verse gap is not counted against a follow cue it is not above",
          "[freeform][follow]")
{
    ApproxTextMeasurer measurer;
    auto doc = linked_doc({"One", "Two", "Three\nFour", "Five"}, {0, 0, 1, 1});
    auto& deck = doc.decks.front();
    deck.cue_flow = {{.id = "c2", .gap_above = 100}};
    auto& box = deck.slides[0].objects[0];
    box.show_upcoming = true;
    box.font_size = 48;
    box.upcoming_font_size = 48;
    box.line_height = 1.0;
    box.line_gap = 0;
    // Its own lines take 196 px, and the follow cue's two lines 96.
    box.h = 300;
    CHECK(plain_lines(compiled_box(doc, deck, 0, measurer))
          == std::vector<std::string>{"One", "Two", "Three", "Four"});
}

TEST_CASE("Cues keep their flow as cues come and go", "[freeform][edit]")
{
    using seventhslide::freeform::CueFlow;
    auto doc = linked_doc({"Zero", "One", "Two", "Three", "Four"}, {0, 0, 0, 0, 1});
    auto& deck = doc.decks.front();
    const std::vector<CueFlow> flow{{.id = "c2", .gap_above = 30},
                                    {.id = "c3", .runs_on = true},
                                    {.id = "c4", .runs_on = true, .in_word = true}};
    deck.cue_flow = flow;

    SECTION("the first of a line going, the next starts it, with its room")
    {
        REQUIRE(seventhslide::freeform::delete_cue(doc, 1));
        const auto* next = deck.flow_of(doc.cues[1]);
        REQUIRE(next != nullptr);
        CHECK_FALSE(next->runs_on);
        CHECK(next->gap_above == 30);
        CHECK(deck.flow_of(doc.cues[2])->runs_on);
        CHECK(deck.cue_flow.size() == 2);
    }

    SECTION("one inside a line going, the word it cut is no longer cut")
    {
        REQUIRE(seventhslide::freeform::delete_cue(doc, 2));
        const auto* next = deck.flow_of(doc.cues[2]);
        REQUIRE(next != nullptr);
        CHECK(next->runs_on);
        CHECK_FALSE(next->in_word);
    }

    SECTION("a cue added inside a line ends what ran on")
    {
        REQUIRE(seventhslide::freeform::insert_cue(doc, 2, "New"));
        const auto* after = deck.flow_of(doc.cues[3]);
        CHECK((after == nullptr || !after->runs_on));
    }

    SECTION("no cues, no flow")
    {
        REQUIRE(seventhslide::freeform::set_line_control(doc, false, false, ""));
        CHECK(deck.cue_flow.empty());
    }
}

TEST_CASE("A verse gap moves with its deck's canvas", "[freeform][canvas]")
{
    auto doc = chord_doc();
    auto& deck = doc.decks.front();
    deck.canvas = {1920, 1080};
    deck.cue_flow = {{.id = "c2", .gap_above = 30}};
    seventhslide::freeform::fit_deck_to_canvas(deck, {3840, 2160});
    CHECK(deck.cue_flow.front().gap_above == 60);
}

TEST_CASE("Cues that run on are one line in the box, its editor and its unlinked text",
          "[freeform][follow]")
{
    using seventhslide::freeform::CueFlow;
    namespace model = seventhslide::model;
    const CueFlow line{};
    const CueFlow after_space{.runs_on = true};
    const CueFlow in_word{.runs_on = true, .in_word = true};
    const Cue verse_number{.chapter = 3, .verse = 16, .show_ref = true};
    struct Joined {
        Cue cue;
        CueFlow flow;
    };
    using Overlays = std::map<std::string, std::string>;
    struct Row {
        std::string name;
        std::vector<Joined> own;
        std::vector<Joined> follow;
        /// Plain text, the lines joined with line breaks.
        std::string shown;
        /// As shown when not set.
        std::optional<std::string> edited;
        std::string edited_follow;
        /// As shown when not set.
        std::optional<std::string> unlinked;
        bool show_chords = false;
        bool hide_verse_refs = false;
        bool bold = false;
        Overlays overlays;
        /// The overlays once what the editor shows is saved as it is.
        Overlays saved;
    };
    const auto words = [](std::string text) { return Cue{.text = std::move(text)}; };
    const std::vector<Row> rows{
        {.name = "a space between, none inside a word",
         .own = {{words("aa"), line}, {words("bb"), after_space}, {words("cc"), in_word}, {words("dd"), line}},
         .shown = "aa bbcc\ndd"},
        {.name = "a space before a cue with no words comes before the next",
         .own = {{words("Amaz"), line}, {words(""), after_space}, {words("ing"), in_word}},
         .shown = "Amaz ing"},
        {.name = "no space owed by a cue with no words",
         .own = {{words("Amaz"), line}, {words(""), in_word}, {words("ing"), in_word}},
         .shown = "Amazing"},
        {.name = "no words to come after",
         .own = {{words(""), line}, {words("bb"), after_space}},
         .shown = "bb"},
        {.name = "the first cue marked as running on",
         .own = {{words("aa"), after_space}, {words("bb"), after_space}},
         .shown = "aa bb"},
        {.name = "follow cues start a line of their own",
         .own = {{words("aa"), line}, {words("bb"), after_space}},
         .follow = {{words("cc"), in_word}, {words("dd"), after_space}, {words("ee"), in_word}},
         .shown = "aa bb\ncc ddee",
         .edited = "aa bb",
         .edited_follow = "\ncc ddee",
         .unlinked = "aa bb"},
        {.name = "a follow line whose first cue has no words",
         .own = {{words("aa"), line}},
         .follow = {{words(""), after_space}, {words("bb"), after_space}},
         .shown = "aa\nbb",
         .edited = "aa",
         .edited_follow = "\nbb",
         .unlinked = "aa"},
        {.name = "a verse number alone",
         .own = {{words("aa"), line}, {verse_number, after_space}, {words("bb"), in_word}},
         .shown = "aa 3:16bb"},
        {.name = "a verse number alone, hidden",
         .own = {{words("aa"), line}, {verse_number, after_space}, {words("bb"), in_word}},
         .shown = "aa bb",
         .hide_verse_refs = true},
        {.name = "one cue styled in a bold box",
         .own = {{words("aa"), line}, {words("bb"), after_space}},
         .shown = "aa bb",
         .bold = true,
         .overlays = {{"c1", "<i>aa</i>"}},
         .saved = {{"c1", "<i>aa</i>"}}},
        // Unlinked text has no line for chords with no words: what runs on from
        // them is on the line before.
        {.name = "a line that starts with chords alone, hidden",
         .own = {{words("Amaz"), line}, {words("[G]"), line}, {words("ing"), in_word}},
         .shown = "Amaz\ning",
         .unlinked = "Amazing"},
        {.name = "a line that starts with chords alone, shown",
         .own = {{words("Amaz"), line}, {words("[G]"), line}, {words("ing"), in_word}},
         .shown = "Amaz\n[G]ing",
         .edited = "Amaz\ning",
         .unlinked = "Amazing",
         .show_chords = true},
        {.name = "a space owed before a line that starts with chords alone",
         .own = {{words("Amaz"), line}, {words(""), after_space}, {words("[G]"), line}, {words("ing"), in_word}},
         .shown = "Amaz\ning",
         .unlinked = "Amaz ing"},
        // The editor's text has none of a cue with no words, its break neither.
        {.name = "a line break styled into a cue with no words",
         .own = {{words("aa"), line}, {words(""), after_space}, {words("bb"), after_space}},
         .shown = "aa\nbb",
         .edited = "aa bb",
         .unlinked = "aa \n bb",
         .overlays = {{"c2", "\n"}}},
    };
    const auto plain = [](const std::string& markup) {
        return model::plain_text_lines(model::parse_markup_lines(markup));
    };
    ApproxTextMeasurer measurer;
    for (const auto& row : rows) {
        INFO(row.name);
        auto doc = chord_doc();
        doc.cues.clear();
        auto& deck = doc.decks.front();
        deck.line_to_slide.clear();
        for (const auto* cues : {&row.own, &row.follow}) {
            for (const auto& [cue, flow] : *cues) {
                auto& added = doc.cues.emplace_back(cue);
                added.id = "c" + std::to_string(doc.cues.size());
                deck.line_to_slide.push_back(cues == &row.own ? 0 : 1);
                deck.cue_flow.push_back(flow);
                deck.cue_flow.back().id = added.id;
            }
        }
        deck.hide_verse_refs = row.hide_verse_refs;
        auto& box = deck.slides[0].objects[0];
        box.show_chords = row.show_chords;
        box.bold = row.bold;
        box.cue_overlays = row.overlays;

        const auto compiled = compiled_box(doc, deck, 0, measurer);
        CHECK(model::plain_text_lines(compiled.lines) == row.shown);

        const auto edit = seventhslide::freeform::linked_edit(doc, deck, 0, box, measurer);
        CHECK(plain(edit.markup) == row.edited.value_or(row.shown) + row.edited_follow);
        std::string own;
        REQUIRE(seventhslide::freeform::owned_linked_markup(doc, deck, 0, edit.upcoming, edit.markup, own));
        CHECK(plain(own) == row.edited.value_or(row.shown));
        Overlays saved;
        REQUIRE(seventhslide::freeform::split_linked_overlays(doc, deck, 0, box, own, saved));
        CHECK(saved == row.saved);

        CHECK(plain(seventhslide::freeform::linked_snapshot_markup(doc, deck, 0, box))
              == row.unlinked.value_or(row.shown));
    }
}

TEST_CASE("Unlinking a box keeps its cues' lines as it showed them", "[freeform][edit]")
{
    auto doc = linked_doc({"aaa", "bbb", "ccc", "[G]", "ddd"}, {0, 0, 0, 0, 0});
    auto& deck = doc.decks.front();
    deck.cue_flow = {{.id = "c2", .runs_on = true}, {.id = "c3", .runs_on = true, .in_word = true}};
    CHECK(seventhslide::freeform::linked_snapshot_markup(doc, deck, 0, deck.slides[0].objects[0])
          == "aaa bbbccc\nddd");
}

TEST_CASE("Words typed where only chords follow are refused", "[freeform][chords]")
{
    const auto doc = linked_doc({"Words", "[G]"}, {0, 0});
    const auto& deck = doc.decks.front();
    std::map<std::string, std::string> overlays;
    CHECK(seventhslide::freeform::split_linked_overlays(doc, deck, 0, deck.slides[0].objects[0], "Words\n", overlays));
    CHECK_FALSE(seventhslide::freeform::split_linked_overlays(doc, deck, 0, deck.slides[0].objects[0], "Words\nExtra", overlays));
}

TEST_CASE("Blank lines after a cue are its own, unless they are the row of a cue of chords",
          "[freeform][chords]")
{
    std::map<std::string, std::string> overlays;
    const auto split = [&](std::vector<Cue> cues, std::string_view text) {
        auto doc = chord_doc();
        doc.cues = std::move(cues);
        auto& deck = doc.decks.front();
        deck.line_to_slide.assign(doc.cues.size(), 0);
        seventhslide::freeform::normalize(doc);
        return seventhslide::freeform::split_linked_overlays(
            doc, deck, 0, deck.slides[0].objects[0], text, overlays);
    };
    const Cue one{.id = "c1", .text = "One"};
    const Cue chords{.id = "c2", .text = "[G]"};
    const Cue two{.id = "c3", .text = "Two"};
    REQUIRE(split({one, two}, "One\n\nTwo\n"));
    CHECK(overlays == std::map<std::string, std::string>{{"c1", "One\n"}, {"c3", "Two\n"}});
    REQUIRE(split({one, chords, two}, "One\n\nTwo"));
    CHECK(overlays.empty());
    CHECK_FALSE(split({one, two}, "OneTwo"));
}

TEST_CASE("A slide's preview key knows the room between its lines", "[freeform][follow]")
{
    auto doc = linked_doc({"A", "B", "A", "B"}, {0, 0, 1, 1});
    auto& deck = doc.decks.front();
    deck.slides[1].objects = deck.slides[0].objects;
    CHECK(seventhslide::freeform::slide_preview_key(doc, deck, 0)
          == seventhslide::freeform::slide_preview_key(doc, deck, 1));
    deck.cue_flow = {{.id = "c4", .gap_above = 30}};
    CHECK(seventhslide::freeform::slide_preview_key(doc, deck, 0)
          != seventhslide::freeform::slide_preview_key(doc, deck, 1));
}

TEST_CASE("A cue split keeps its chords, its styling and the line after it", "[freeform][edit][chords]")
{
    using seventhslide::freeform::CueFlow;
    auto doc = chord_doc();
    doc.cues[0].text = "Amazing [G]grace, how [C]sweet";
    doc.cues[0].verse_type = "Verse";
    doc.cues[0].verse_number = 2;
    auto& deck = doc.decks.front();
    deck.line_to_slide = {0, 0};
    deck.slides.resize(1);
    deck.cue_flow = {CueFlow{.id = "c2", .runs_on = true}};
    auto& overlays = deck.slides[0].objects.front().cue_overlays;
    overlays["c1"] = "Amazing <color=#ff0000>grace, how</color> \nsweet";

    // Typed over since: "so" is new, in what was one red run.
    REQUIRE(seventhslide::freeform::split_cue(doc, 0, "Amazing [G]grace, \nso how\n [C]sweet"));
    REQUIRE(doc.cues.size() == 4);
    CHECK(doc.cues[0].text == "Amazing [G]grace,");
    CHECK(doc.cues[1].text == "so how");
    CHECK(doc.cues[2].text == "[C]sweet");
    CHECK(doc.cues[2].verse_type == "Verse");
    CHECK(doc.cues[2].verse_number == 2);
    CHECK(overlays.at("c1") == "Amazing <color=#ff0000>grace,</color>");
    CHECK(overlays.at(doc.cues[1].id) == "<color=#ff0000>so how</color>");
    CHECK_FALSE(overlays.contains(doc.cues[2].id));
    CHECK(deck.line_to_slide == std::vector<int>{0, 0, 0, 0});
    REQUIRE(deck.flow_of(doc.cues[3]) != nullptr);
    CHECK(deck.flow_of(doc.cues[3])->runs_on);

    CHECK_FALSE(seventhslide::freeform::split_cue(doc, 9, "a\nb"));

    // The spaces go from inside a tag too.
    REQUIRE(seventhslide::freeform::split_cue(
        doc, 0, "<b>Amazing </b>\n<b> </b> <color=#ff0000> [G]grace</color> "));
    CHECK(doc.cues[0].text == "<b>Amazing</b>");
    CHECK(doc.cues[1].text == "<color=#ff0000>[G]grace</color>");
}

TEST_CASE("A cue's double is styled as it is", "[freeform][edit][chords]")
{
    auto doc = chord_doc();
    auto& overlays = doc.decks.front().slides[0].objects.front().cue_overlays;
    overlays["c1"] = "<color=#ff0000>Amazing</color> \ngrace";
    REQUIRE(seventhslide::freeform::duplicate_cue(doc, 0));
    REQUIRE(doc.cues.size() == 3);
    CHECK(doc.cues[1].text == "Amazing [G]grace");
    CHECK(doc.cues[1].id != "c1");
    CHECK(overlays.at(doc.cues[1].id) == overlays.at("c1"));
}

TEST_CASE("A cue moved away from the line it ran on from starts a line of its own",
          "[freeform][edit]")
{
    using seventhslide::freeform::CueFlow;
    auto doc = linked_doc({"First", "of a line", "Next"}, {0, 1, 2});
    auto& deck = doc.decks.front();
    deck.cue_flow = {CueFlow{.id = "c2", .runs_on = true}, CueFlow{.id = "c3", .gap_above = 30}};

    REQUIRE(seventhslide::freeform::reorder_slides(doc, 1, 2, deck.output_id));
    REQUIRE(doc.cues[1].id == "c3");
    REQUIRE(doc.cues[2].id == "c2");
    const auto* moved = deck.flow_of(doc.cues[2]);
    CHECK((moved == nullptr || !moved->runs_on));
    // Room above a line is no matter of what came before it.
    REQUIRE(deck.flow_of(doc.cues[1]) != nullptr);
    CHECK(deck.flow_of(doc.cues[1])->gap_above == 30);
}

TEST_CASE("Cues that stay together through a move keep running on", "[freeform][edit]")
{
    using seventhslide::freeform::CueFlow;
    auto doc = linked_doc({"Before", "First", "of a line"}, {0, 1, 1});
    auto& deck = doc.decks.front();
    deck.cue_flow = {CueFlow{.id = "c3", .runs_on = true, .in_word = true}};

    REQUIRE(seventhslide::freeform::reorder_slides(doc, 1, 0, deck.output_id));
    REQUIRE(doc.cues[1].id == "c3");
    const auto* kept = deck.flow_of(doc.cues[1]);
    REQUIRE(kept != nullptr);
    CHECK(kept->runs_on);
    CHECK(kept->in_word);
}

TEST_CASE("A blank follow line is as tall as a following line's size", "[freeform][follow]")
{
    ApproxTextMeasurer measurer;
    auto doc = linked_doc({"Words", ""}, {0, 1});
    auto& box = doc.decks.front().slides[0].objects.front();
    box.show_upcoming = true;
    box.font_size = 300;
    box.upcoming_font_size = 100;  // 33.33% of the box, which no whole percent is
    const auto compiled = compiled_box(doc, doc.decks.front(), 0, measurer);
    const auto laid = seventhslide::layout::lay_out_overlay(compiled, measurer);
    REQUIRE(laid.rows.size() == 2);
    CHECK(laid.rows[1].height
          == seventhslide::layout::line_box_height_px(100.0, compiled.line_height));
}
