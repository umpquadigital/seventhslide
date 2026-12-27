#include "scene_test_helpers.hpp"

#include <seventhslide/model/output_library.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::model::OutputConfig;
using seventhslide::model::reorder_outputs;
using seventhslide::model::sanitize_output_name;
using seventhslide::model::unique_output_name;
using seventhslide::model::update_output_settings;
using seventhslide::test::output_names;

namespace {

/// Append a new output the way the app does, and return a copy of it.
OutputConfig add_output(std::vector<OutputConfig>& outs, std::string_view name)
{
    outs.push_back(seventhslide::theme::new_output(name, outs));
    return outs.back();
}

}  // namespace

TEST_CASE("output_library sanitizes and uniquifies names", "[model]")
{
    REQUIRE(sanitize_output_name("  Main/Out:1  ") == "MainOut1");
    REQUIRE(sanitize_output_name(". .Main. .") == "Main");
    REQUIRE(sanitize_output_name("a..b...c") == "ab.c");
    REQUIRE(sanitize_output_name(std::string(63, 'a') + ". b") == std::string(63, 'a'));
    REQUIRE(sanitize_output_name("a/b\\c:d*e?f\"g<h>i|j") == "abcdefghij");
    for (char control = 0; control < 0x20; ++control) {
        CAPTURE(static_cast<int>(control));
        REQUIRE(sanitize_output_name(std::string("a") + control + "b") == "ab");
    }
    REQUIRE(sanitize_output_name("...") == "Output");
    REQUIRE(sanitize_output_name(" . / . ") == "Output");
    REQUIRE(sanitize_output_name("") == "Output");

    const std::vector<OutputConfig> outs{{.name = "Main"}};
    REQUIRE(unique_output_name("Main", outs) == "Main 2");
    REQUIRE(unique_output_name("main", outs) == "main 2");
    REQUIRE(unique_output_name("Main", outs, 0) == "Main");
}

TEST_CASE("unique_output_name numbers a long name from its 60-character cut", "[model]")
{
    std::vector<OutputConfig> outs(1);
    // A free name is kept whole, up to the 64 the sanitiser allows.
    const std::string long_name(64, 'a');
    REQUIRE(unique_output_name(long_name, outs) == long_name);

    // Taken, it is cut to 60 before the number goes on.
    outs[0].name = long_name;
    REQUIRE(unique_output_name(long_name, outs) == std::string(60, 'a') + " 2");

    // The cut drops the spaces and dots it leaves at the end.
    const std::string dotted = std::string(58, 'b') + ". cccc";
    REQUIRE(sanitize_output_name(dotted) == dotted);
    outs[0].name = dotted;
    REQUIRE(unique_output_name(dotted, outs) == std::string(58, 'b') + " 2");

    // Numbering skips taken numbers, ignoring case.
    outs[0].name = "Main";
    outs.push_back({.name = "main 2"});
    REQUIRE(unique_output_name("MAIN", outs) == "MAIN 3");
}

TEST_CASE("An output name is cut between characters, never inside one", "[model]")
{
    // Each character is three bytes.
    std::string wide;
    for (int i = 0; i < 22; ++i) {
        wide += "語";
    }

    // Capped at 64 bytes, it keeps the 21 whole characters that fit.
    CHECK(sanitize_output_name(wide) == wide.substr(0, 63));

    // Taken, it is numbered from the whole characters in its first 60 bytes.
    const std::string name = "a" + wide.substr(0, 63);
    REQUIRE(sanitize_output_name(name) == name);
    const std::vector<OutputConfig> outs{{.name = name}};
    CHECK(unique_output_name(name, outs) == name.substr(0, 58) + " 2");
}

TEST_CASE("every output gets a stable id that no other output shares", "[model][outputs]")
{
    std::vector<OutputConfig> outs(3);
    outs[0].id = "keep";
    outs[1].id = "keep";  // duplicate: the later one is re-issued
    // outs[2] has none
    auto again = outs;

    REQUIRE(seventhslide::model::ensure_output_ids(outs));
    REQUIRE(outs[0].id == "keep");
    REQUIRE_FALSE(outs[1].id.empty());
    REQUIRE_FALSE(outs[2].id.empty());
    REQUIRE(outs[1].id != "keep");
    REQUIRE(outs[1].id != outs[2].id);

    // The same outputs get the same ids: a library this computer only views
    // is put right on every open and never written.
    REQUIRE(seventhslide::model::ensure_output_ids(again));
    CHECK(std::ranges::equal(outs, again, {}, &OutputConfig::id, &OutputConfig::id));

    // Already valid: nothing to do.
    REQUIRE_FALSE(seventhslide::model::ensure_output_ids(outs));
    REQUIRE(seventhslide::model::find_output_by_id(outs, outs[2].id) == &outs[2]);
    REQUIRE(seventhslide::model::find_output_by_id(outs, "") == nullptr);
}

TEST_CASE("renaming an output keeps its id", "[model][outputs]")
{
    std::vector<OutputConfig> outs;
    const auto added = add_output(outs, "Main");
    REQUIRE_FALSE(added.id.empty());

    auto edited = outs[0];
    edited.name = "Stage";
    REQUIRE(update_output_settings(outs, 0, edited).empty());
    REQUIRE(outs[0].name == "Stage");
    REQUIRE(outs[0].id == added.id);
    REQUIRE(add_output(outs, "Stage").name == "Stage 2");
}

TEST_CASE("An output edited under the name it had keeps it, though another has it too", "[model][outputs]")
{
    std::vector<OutputConfig> outs;
    add_output(outs, "Main");
    add_output(outs, "Side");
    outs[1].name = "Main";
    auto edited = outs[1];
    edited.icon = "projector";
    REQUIRE(update_output_settings(outs, 1, edited).empty());
    CHECK(output_names(outs) == std::vector<std::string>{"Main", "Main"});
}

TEST_CASE("a rejected output reorder leaves the list untouched", "[model][outputs]")
{
    std::vector<OutputConfig> outs;
    const auto main = add_output(outs, "Main").id;
    const auto stage = add_output(outs, "Stage").id;
    add_output(outs, "Foldback");
    const auto before = output_names(outs);

    SECTION("an unknown id after a known one")
    {
        REQUIRE(reorder_outputs(outs, {stage, "gone", main}) == "The outputs have changed. Try again.");
    }
    SECTION("a repeated id")
    {
        REQUIRE(reorder_outputs(outs, {stage, stage, main}) == "The outputs have changed. Try again.");
    }
    SECTION("too few ids")
    {
        REQUIRE(reorder_outputs(outs, {stage, main}) == "The outputs have changed. Try again.");
    }

    REQUIRE(output_names(outs) == before);
    REQUIRE_FALSE(outs[0].song_themes.empty());
}

TEST_CASE("outputs of one name are reordered", "[model][outputs]")
{
    // Two computers may each add a "Stage".
    std::vector<OutputConfig> outs{{.id = "a", .name = "Stage"}, {.id = "b", .name = "Stage"}};
    REQUIRE(reorder_outputs(outs, {"b", "a"}).empty());
    CHECK(outs[0].id == "b");
    CHECK(outs[1].id == "a");
}

TEST_CASE("an output's icon round-trips, and an unknown one is the default", "[model][outputs]")
{
    std::vector<OutputConfig> outs;
    add_output(outs, "Stage");
    REQUIRE(outs[0].icon == seventhslide::model::k_default_output_icon);

    auto edited = outs[0];
    edited.icon = "projector";
    REQUIRE(update_output_settings(outs, 0, edited).empty());
    REQUIRE(OutputConfig::from_dict(outs[0].to_persist_dict()).icon == "projector");

    edited.icon = "not-an-icon";
    REQUIRE(update_output_settings(outs, 0, edited).empty());
    REQUIRE(outs[0].icon == seventhslide::model::k_default_output_icon);

    auto stored = outs[0].to_persist_dict();
    stored["icon"] = "bogus";
    REQUIRE(OutputConfig::from_dict(stored).icon == seventhslide::model::k_default_output_icon);
}

TEST_CASE("A list of more outputs than a library has keeps the first of them", "[outputs]")
{
    std::vector<OutputConfig> outputs(seventhslide::model::k_max_outputs + 6);
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        outputs[i].id = "o" + std::to_string(i);
    }
    CHECK(seventhslide::model::trim_outputs(outputs));
    REQUIRE(outputs.size() == seventhslide::model::k_max_outputs);
    CHECK(outputs.front().id == "o0");
    CHECK(outputs.back().id == "o63");
    CHECK_FALSE(seventhslide::model::trim_outputs(outputs));
}
