#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "freeform_test_helpers.hpp"

#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/editor.hpp>
#include <seventhslide/model/transition.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

using seventhslide::freeform::Deck;
using seventhslide::freeform::Document;
using seventhslide::freeform::Editor;
using seventhslide::freeform::find_deck;
using seventhslide::freeform::normalize;
using seventhslide::freeform::Object;
using seventhslide::freeform::Slide;
using seventhslide::test::editor_of;
using seventhslide::test::linked_doc;

namespace {

/// A slide with one box of font size ``size`` (how a test tells looks apart).
Slide slide(const std::string& id, int size)
{
    Object box;
    box.id = id + "-box";
    box.x = 960;
    box.y = 100;
    box.w = 400;
    box.h = 200;
    box.font_size = size;
    box.cue_linked = true;
    return {.id = id, .objects = {box}};
}

/// Lower Thirds, in size 30. ``map`` has the slide of each line: by default two
/// verse lines a slide, then a chorus line a slide.
Deck lower_thirds(std::vector<int> map = {0, 0, 1, 1, 2, 3})
{
    Deck deck{.output_id = "LT"};
    for (int i = 0; i <= map.back(); ++i) {
        deck.slides.push_back(slide("l" + std::to_string(i + 1), 30));
    }
    deck.line_to_slide = std::move(map);
    return deck;
}

/// Four verse lines and two chorus lines. Main shows the verse on one slide
/// and the chorus on another, in size 60; ``lt`` is the second deck.
Document song(Deck lt)
{
    auto doc = linked_doc({"verse one", "verse two", "verse three", "verse four", "chorus one", "chorus two"},
                          {0, 0, 0, 0, 1, 1});
    auto& slides = doc.decks.front().slides;
    slides = {slide("m1", 60), slide("m2", 60)};
    slides[1].objects.front().cue_overlays = {{"c5", "<b>chorus one</b>"}};
    doc.decks.push_back(std::move(lt));
    return doc;
}

const Deck& deck_of(const Editor& ed, const char* output)
{
    const auto* d = find_deck(ed.document(), output);
    REQUIRE(d != nullptr);
    return *d;
}

std::vector<int> sizes(const Deck& d)
{
    std::vector<int> out;
    for (const auto& s : d.slides) {
        out.push_back(s.objects.empty() ? 0 : s.objects.front().font_size);
    }
    return out;
}

std::vector<std::string> cue_texts(const Document& doc)
{
    std::vector<std::string> out;
    for (const auto& cue : doc.cues) {
        out.push_back(cue.text);
    }
    return out;
}

} // namespace

TEST_CASE("Slides pasted onto another output land on their lines", "[freeform][paste]")
{
    auto ed = editor_of(song(lower_thirds()));
    ed.select_slide(0);
    ed.extend_slide_selection(1);
    REQUIRE(ed.slide_range_first() == 0);
    REQUIRE(ed.slide_range_last() == 1);
    REQUIRE(ed.copy_slides());
    REQUIRE(ed.can_paste());

    ed.set_output("LT");
    ed.select_slide(3);
    REQUIRE(ed.paste());

    // Lower Thirds splits the lines as Main does, in Main's look.
    const auto& lt = deck_of(ed, "LT");
    CHECK(lt.line_to_slide == std::vector<int>{0, 0, 0, 0, 1, 1});
    CHECK(sizes(lt) == std::vector<int>{60, 60});
    CHECK(lt.slides[1].objects.front().cue_overlays.at("c5") == "<b>chorus one</b>");
    // The copies are the deck's own: ids of their own.
    const auto& main = deck_of(ed, "out-main");
    CHECK(lt.slides[0].id != main.slides[0].id);
    CHECK(lt.slides[0].objects.front().id != main.slides[0].objects.front().id);
    // No line came or went, and Main is as it was.
    CHECK(ed.document().cues.size() == 6);
    CHECK(sizes(main) == std::vector<int>{60, 60});
    // The pasted slides are picked.
    CHECK(ed.slide_range_first() == 0);
    CHECK(ed.slide_range_last() == 1);
    CHECK(ed.slide_index() == 0);

    // One undo takes it all back.
    REQUIRE(ed.undo());
    CHECK(deck_of(ed, "LT").line_to_slide == std::vector<int>{0, 0, 1, 1, 2, 3});
    CHECK(sizes(deck_of(ed, "LT")) == std::vector<int>{30, 30, 30, 30});
}

TEST_CASE("A slide pasted onto another output changes only its lines there", "[freeform][paste]")
{
    SECTION("its lines on slides of their own")
    {
        auto ed = editor_of(song(lower_thirds()));
        ed.select_slide(1);
        REQUIRE(ed.copy_slides());
        ed.set_output("LT");
        const auto before = deck_of(ed, "LT");
        REQUIRE(ed.paste());
        const auto& lt = deck_of(ed, "LT");
        CHECK(lt.line_to_slide == std::vector<int>{0, 0, 1, 1, 2, 2});
        CHECK(sizes(lt) == std::vector<int>{30, 30, 60});
        CHECK(lt.slides[0].id == before.slides[0].id);
        CHECK(lt.slides[1].id == before.slides[1].id);
        CHECK(ed.slide_index() == 2);
    }
    SECTION("its lines sharing a slide with others")
    {
        // Lower Thirds: one | two three | four chorus-one | chorus-two.
        auto ed = editor_of(song(lower_thirds({0, 1, 1, 2, 2, 3})));
        ed.select_slide(1);
        REQUIRE(ed.copy_slides());
        ed.set_output("LT");
        REQUIRE(ed.paste());
        // "four" keeps its slide; the chorus is Main's.
        const auto& lt = deck_of(ed, "LT");
        CHECK(lt.line_to_slide == std::vector<int>{0, 1, 1, 2, 3, 3});
        CHECK(sizes(lt) == std::vector<int>{30, 30, 30, 60});
        CHECK(lt.slides[2].id == "l3");
    }
}

TEST_CASE("Slides pasted where they were copied repeat their lines", "[freeform][paste]")
{
    SECTION("after the last slide")
    {
        auto ed = editor_of(song(lower_thirds()));
        ed.select_slide(1);
        REQUIRE(ed.copy_slides());
        REQUIRE(ed.paste());

        const auto& doc = ed.document();
        CHECK(cue_texts(doc)
              == std::vector<std::string>{"verse one", "verse two", "verse three", "verse four",
                                          "chorus one", "chorus two", "chorus one", "chorus two"});
        // The copies are lines of their own.
        CHECK(doc.cues[6].id != "c5");
        CHECK(doc.cues[7].id != "c6");
        const auto& main = deck_of(ed, "out-main");
        CHECK(main.line_to_slide == std::vector<int>{0, 0, 0, 0, 1, 1, 2, 2});
        CHECK(ed.slide_index() == 2);
        // The pasted box styles the copy of its line as it styled the line.
        const auto& overlays = main.slides[2].objects.front().cue_overlays;
        CHECK(overlays.at(doc.cues[6].id) == "<b>chorus one</b>");
        CHECK_FALSE(overlays.contains("c5"));

        // Lower Thirds shows the lines again as it shows them: a slide each,
        // copies of its own.
        const auto& lt = deck_of(ed, "LT");
        CHECK(lt.line_to_slide == std::vector<int>{0, 0, 1, 1, 2, 3, 4, 5});
        CHECK(sizes(lt) == std::vector<int>{30, 30, 30, 30, 30, 30});
        CHECK(lt.slides[4].id != "l3");
    }
    SECTION("between two slides")
    {
        auto ed = editor_of(song(lower_thirds()));
        ed.select_slide(1);
        REQUIRE(ed.copy_slides());
        ed.select_slide(0);
        REQUIRE(ed.paste());

        CHECK(cue_texts(ed.document())
              == std::vector<std::string>{"verse one", "verse two", "verse three", "verse four",
                                          "chorus one", "chorus two", "chorus one", "chorus two"});
        CHECK(deck_of(ed, "out-main").line_to_slide == std::vector<int>{0, 0, 0, 0, 1, 1, 2, 2});
        CHECK(ed.slide_index() == 1);
        const auto& lt = deck_of(ed, "LT");
        CHECK(lt.line_to_slide == std::vector<int>{0, 0, 1, 1, 2, 3, 4, 5});
        CHECK(lt.slides[4].id == "l3");
        CHECK(lt.slides[5].id == "l4");
    }
    SECTION("into the middle of another output's slide")
    {
        // Lower Thirds: one two | three four chorus-one | chorus-two.
        auto ed = editor_of(song(lower_thirds({0, 0, 1, 1, 1, 2})));
        ed.select_slide(1);
        REQUIRE(ed.copy_slides());
        ed.select_slide(0);
        REQUIRE(ed.paste());
        // The new lines come after "four": Lower Thirds' middle slide splits
        // around them, its rest on a copy.
        const auto& lt = deck_of(ed, "LT");
        CHECK(lt.line_to_slide == std::vector<int>{0, 0, 1, 1, 2, 3, 4, 5});
        CHECK(lt.slides[1].id == "l2");
        CHECK(lt.slides[4].id != "l2");
        CHECK(lt.slides[5].id == "l3");
    }
}

TEST_CASE("Lines pasted again after their verse play as a section of their own", "[freeform][paste][sections]")
{
    auto doc = song(lower_thirds());
    REQUIRE(seventhslide::freeform::set_cue_verse(doc, 4, "Chorus", 1));
    REQUIRE(seventhslide::freeform::set_cue_verse(doc, 5, "Chorus", 1));
    auto ed = editor_of(doc);
    ed.select_slide(1);
    REQUIRE(ed.copy_slides());
    REQUIRE(ed.paste());

    const auto& cues = ed.document().cues;
    REQUIRE(cues.size() == 8);
    CHECK(cues[6].section_start);
    CHECK_FALSE(cues[7].section_start);
    const auto sections = seventhslide::freeform::cue_sections(cues);
    CHECK(sections.codes == std::vector<std::string>{"", "c1", "c1"});
    CHECK(sections.cue_section == std::vector<int>{0, 0, 0, 0, 1, 1, 2, 2});
}

TEST_CASE("Pasted slides keep their transitions and notes", "[freeform][paste]")
{
    using seventhslide::model::Transition;
    using seventhslide::model::TransitionType;
    const Transition fade{.type = TransitionType::Fade, .duration_ms = 800};
    const Transition wipe{.type = TransitionType::Wipe, .duration_ms = 300};
    auto doc = song(lower_thirds());
    auto& first = find_deck(doc, "out-main")->slides[0];
    first.transition = fade;
    first.background_transition = wipe;
    first.notes = "Pause here";

    auto ed = editor_of(doc);
    ed.select_slide(0);
    REQUIRE(ed.copy_slides());

    const auto check = [&](const char* output, int index) {
        INFO(output << " slide " << index);
        const auto& pasted = deck_of(ed, output).slides.at(index);
        CHECK(pasted.id != deck_of(ed, "out-main").slides[0].id);
        CHECK(pasted.transition == fade);
        CHECK(pasted.background_transition == wipe);
        CHECK(pasted.notes == "Pause here");
    };
    SECTION("onto another output")
    {
        ed.set_output("LT");
        REQUIRE(ed.paste());
        check("LT", 0);
    }
    SECTION("where they were copied")
    {
        REQUIRE(ed.paste());
        check("out-main", 1);
    }
}

TEST_CASE("Pasted slides are laid out for the output's canvas", "[freeform][paste]")
{
    auto lt = lower_thirds();
    lt.canvas = {960, 540};
    auto ed = editor_of(song(std::move(lt)));
    ed.select_slide(0);
    REQUIRE(ed.copy_slides());
    ed.set_output("LT");
    REQUIRE(ed.paste());
    const auto& box = deck_of(ed, "LT").slides[0].objects.front();
    CHECK(box.x == Catch::Approx(480));
    CHECK(box.w == Catch::Approx(200));
    CHECK(box.font_size == 30);
}

TEST_CASE("Without line control pasted slides come on every output", "[freeform][paste]")
{
    auto doc = song(lower_thirds());
    doc.line_control = false;
    doc.cues.clear();
    // Two slides on each output, in step.
    find_deck(doc, "LT")->slides.resize(2);
    normalize(doc);
    auto ed = editor_of(doc);
    REQUIRE(deck_of(ed, "LT").slide_count() == 2);
    REQUIRE(deck_of(ed, "out-main").slide_count() == 2);

    SECTION("on the output copied from, each output repeats its own")
    {
        ed.select_slide(0);
        REQUIRE(ed.copy_slides());
        ed.select_slide(1);
        REQUIRE(ed.paste());
        CHECK(sizes(deck_of(ed, "out-main")) == std::vector<int>{60, 60, 60});
        CHECK(sizes(deck_of(ed, "LT")) == std::vector<int>{30, 30, 30});
        CHECK(ed.slide_index() == 2);
    }
    SECTION("on another output, that output takes the copy")
    {
        ed.select_slide(0);
        REQUIRE(ed.copy_slides());
        ed.set_output("LT");
        ed.select_slide(0);
        REQUIRE(ed.paste());
        CHECK(sizes(deck_of(ed, "LT")) == std::vector<int>{30, 60, 30});
        CHECK(sizes(deck_of(ed, "out-main")) == std::vector<int>{60, 60, 60});
        CHECK(deck_of(ed, "LT").line_to_slide == std::vector<int>{0, 1, 2});
    }
}

TEST_CASE("A slide holding no lines pastes alone", "[freeform][paste]")
{
    auto ed = editor_of(song(lower_thirds()));
    ed.select_slide(1);
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.slide_index() == 2);
    REQUIRE(ed.current_slide()->objects.empty());
    REQUIRE(ed.copy_slides());
    ed.set_output("LT");
    ed.select_slide(0);
    REQUIRE(ed.paste());
    const auto& lt = deck_of(ed, "LT");
    CHECK(lt.slide_count() == 5);
    CHECK(lt.line_to_slide == std::vector<int>{0, 0, 2, 2, 3, 4});
    CHECK(ed.slide_index() == 1);
    CHECK(ed.document().cues.size() == 6);
}

TEST_CASE("The slides picked run from the first picked to the last", "[freeform][paste]")
{
    auto ed = editor_of(song(lower_thirds()), "LT");
    ed.select_slide(2);
    ed.extend_slide_selection(0);
    CHECK(ed.slide_range_first() == 0);
    CHECK(ed.slide_range_last() == 2);
    CHECK(ed.slide_index() == 0);
    ed.extend_slide_selection(3);
    CHECK(ed.slide_range_first() == 2);
    CHECK(ed.slide_range_last() == 3);

    ed.select_all_slides();
    CHECK(ed.slide_range_first() == 0);
    CHECK(ed.slide_range_last() == 3);
    REQUIRE(ed.copy_slides());

    // Picking one slide, or another output, picks that alone.
    ed.select_slide(1);
    CHECK(ed.slide_range_first() == 1);
    CHECK(ed.slide_range_last() == 1);
    ed.select_all_slides();
    ed.set_output("out-main");
    CHECK(ed.slide_range_first() == ed.slide_range_last());
}

TEST_CASE("A cue deleted takes what objects held for it along", "[freeform]")
{
    auto doc = song(lower_thirds());
    auto& box = doc.decks.front().slides.front().objects.front();
    box.cue_overlays = {{"c1", "one"}, {"c2", "two"}};
    box.cue_ref_looks = {{"c1", "<b>1</b>"}, {"c2", "<b>2</b>"}};
    REQUIRE(doc.cues.front().id == "c1");
    REQUIRE(seventhslide::freeform::delete_cue(doc, 0));
    CHECK(box.cue_overlays == std::map<std::string, std::string>{{"c2", "two"}});
    CHECK(box.cue_ref_looks == std::map<std::string, std::string>{{"c2", "<b>2</b>"}});
}
