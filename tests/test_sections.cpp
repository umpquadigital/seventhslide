// Where the sections of what plays start, and which one a move to a section
// goes to (build/sections.hpp).

#include "scene_test_helpers.hpp"

#include <seventhslide/build/sections.hpp>
#include <seventhslide/layout/text_measurer.hpp>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using seventhslide::build::Repeat;
using seventhslide::build::SectionStart;
using seventhslide::build::SlideBuildInput;
using seventhslide::build::SlideBuildResult;
using seventhslide::build::adjacent_section;
using seventhslide::build::find_section;
using seventhslide::build::section_starts;

namespace {

const std::vector<seventhslide::model::OutputConfig> k_main{{.id = "out-main", .name = "Main"}};

SlideBuildResult built(const SlideBuildInput& in)
{
    seventhslide::layout::ApproxTextMeasurer measurer;
    return seventhslide::build::build_slides(in, measurer);
}

/// Two lines a section, but the bridge's one.
SlideBuildResult song(std::string order)
{
    return built(seventhslide::test::song_input(
        "---[Verse:1]---\nA\nB\n\n---[Pre-Chorus:2]---\nC\nD\n\n---[Chorus:1]---\nE\nF\n\n"
        "---[Verse:2]---\nG\nH\n\n---[Bridge:1]---\nI",
        std::move(order), k_main));
}

}  // namespace

TEST_CASE("A song's sections are its verse-order entries, by code", "[build][sections]")
{
    CHECK(section_starts(song("v1 c1 c1 b1"))
          == std::vector<SectionStart>{{0, "v1"}, {2, "c1"}, {4, "c1"}, {6, "b1"}});
}

TEST_CASE("A move to a section goes to the next one ahead", "[build][sections]")
{
    // v1 0-1, c1 2-3, v2 4-5, c1 6-7, b1 8, c1 9-10
    const auto play = song("v1 c1 v2 c1 b1 c1");
    const auto ahead = [&](std::string_view code, int line) {
        return find_section(play, code, line, Repeat::Ahead);
    };
    CHECK(ahead("c1", 0) == 2);
    CHECK(ahead("c1", 5) == 6);
    CHECK(ahead("b1", 0) == 8);
    // Its own section starts again.
    CHECK(ahead("c1", 6) == 6);
    CHECK(ahead("c1", 7) == 6);
    // None ahead: the nearest behind.
    CHECK(ahead("v1", 9) == 0);
    CHECK(find_section(song("c1 v1 c1 b1"), "c1", 6, Repeat::Ahead) == 4);
}

TEST_CASE("A move to a section can go to the first there is", "[build][sections]")
{
    const auto play = song("v1 c1 v2 c1 b1 c1");
    for (const int line : {0, 3, 7, 10}) {
        CHECK(find_section(play, "c1", line, Repeat::First) == 2);
    }
}

TEST_CASE("A type's letter alone names any of its sections", "[build][sections]")
{
    const auto play = song("v1 p2 c1");
    CHECK(find_section(play, "p", 0, Repeat::Ahead) == 2);
    CHECK(find_section(play, "p1", 0, Repeat::Ahead) == std::nullopt);
}

TEST_CASE("A section the song does not have is not found", "[build][sections]")
{
    for (const std::string code : {"c2", "e", "", "v", "misc"}) {
        INFO(code);
        CHECK(find_section(song("c1 b1"), code, 0, Repeat::Ahead) == std::nullopt);
    }
    CHECK(find_section(built(seventhslide::test::song_input("One\n\nTwo", "v1", k_main)), "", 0,
                       Repeat::Ahead)
          == std::nullopt);
    CHECK(find_section({}, "v1", 0, Repeat::Ahead) == std::nullopt);
}

TEST_CASE("The section before and after stop at the ends", "[build][sections]")
{
    const auto play = song("v1 c1 c1");
    CHECK(adjacent_section(play, 0, +1) == 2);
    CHECK(adjacent_section(play, 3, +1) == 4);
    CHECK(adjacent_section(play, 5, +1) == std::nullopt);
    CHECK(adjacent_section(play, 5, -1) == 2);
    CHECK(adjacent_section(play, 1, -1) == std::nullopt);
    CHECK(adjacent_section({}, 0, +1) == std::nullopt);
}

TEST_CASE("A Bible passage's sections are its verses", "[build][sections]")
{
    std::string wide;
    for (int i = 0; i < 400; ++i) {
        wide += "word ";
    }
    const auto play = built(seventhslide::test::bible_input(
        3, {{16, wide}, {17, "For God sent not his Son"}}, k_main));
    REQUIRE(play.player.total_lines() > 2);
    const int last = play.player.total_lines() - 1;
    CHECK(section_starts(play) == std::vector<SectionStart>{{0, "3:16"}, {last, "3:17"}});
    CHECK(find_section(play, "3:17", 0, Repeat::Ahead) == last);
    CHECK(adjacent_section(play, 0, +1) == last);
}

TEST_CASE("A Freeform item's sections are its cues' runs, and a gallery has none", "[build][sections]")
{
    auto in = seventhslide::test::input_for(seventhslide::model::ContentKind::Freeform,
                                            {{.id = "out-none", .name = "None"}, k_main.front()});
    in.freeform.cues = {{.id = "a", .text = "One", .verse_type = "Verse", .verse_number = 1},
                        {.id = "b", .text = "Two", .verse_type = "Verse", .verse_number = 1},
                        {.id = "c", .text = "Three", .verse_type = "Chorus", .verse_number = 1}};
    // The first output has no deck.
    in.freeform.decks = {{.output_id = "out-main", .slides = {{}, {}}, .line_to_slide = {0, 0, 1}}};

    in.freeform.line_control = true;
    CHECK(section_starts(built(in)) == std::vector<SectionStart>{{0, "v1"}, {2, "c1"}});
    in.freeform.line_control = false;
    CHECK(section_starts(built(in)).empty());
}
