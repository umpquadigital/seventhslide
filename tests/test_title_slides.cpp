#include <catch2/catch_test_macros.hpp>

#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/build/song_layout.hpp>
#include <seventhslide/build/title_slides.hpp>
#include <seventhslide/layout/text_measurer.hpp>

#include <nlohmann/json.hpp>

#include <string>

using seventhslide::build::LayoutResult;
using seventhslide::build::compute_song_layout;
using seventhslide::build::should_show_title_upcoming;
using seventhslide::build::show_upcoming_on_title;
using seventhslide::test::fixtures_dir;
using seventhslide::test::LenTextMeasurer;
using seventhslide::test::load_json;
using seventhslide::test::require_slide_groups;

TEST_CASE("title slide policy helpers", "[layout][title]")
{
    seventhslide::theme::ResolvedTheme theme;
    theme.behavior.follow_lines = 2;
    theme.behavior.title_slide_show_lines = true;
    REQUIRE(should_show_title_upcoming(theme));
    theme.behavior.follow_lines = 0;
    REQUIRE_FALSE(should_show_title_upcoming(theme));
    theme.behavior.follow_lines = 2;
    theme.behavior.title_slide_show_lines = false;
    REQUIRE_FALSE(should_show_title_upcoming(theme));
}

TEST_CASE("show_upcoming_on_title matches the golden fixture", "[layout][title]")
{
    const auto doc = load_json(fixtures_dir("layout") / "title_slides.expected.json");
    for (const auto& c : doc) {
        const auto id = c.at("id").get<std::string>();
        INFO(id);
        LayoutResult result;
        if (c.contains("all_lines")) {
            for (std::size_t i = 0; i < c.at("all_lines").size(); ++i) {
                result.lines.push_back({.text = c.at("all_lines")[i].get<std::string>(),
                                        .label = c.at("line_labels")[i].get<std::string>()});
            }
        } else {
            seventhslide::build::LayoutLine line{.label = "t1", .is_title = true};
            result.lines.push_back(std::move(line));
        }
        for (const auto& g : c.at("base_groups")) {
            result.groups.push_back({.indices = g.at("indices").get<std::vector<int>>(),
                                     .active_count = g.at("active_count").get<int>(),
                                     .is_title = g.value("is_title", false)});
        }
        for (std::size_t i = 0; i < result.groups.size(); ++i) {
            if (result.groups[i].is_title) {
                show_upcoming_on_title(result, i, false);
            }
        }
        require_slide_groups(c.at("result_groups"), result.groups);
    }
}

TEST_CASE("An empty order lays out nothing", "[layout][title]")
{
    LenTextMeasurer measurer;
    const auto none =
        compute_song_layout(seventhslide::test::resolved_from_flat(nlohmann::json::object()), measurer,
                            "---[Verse:1]---\nHello\nWorld\n", "");
    REQUIRE(none.lines.empty());
    REQUIRE(none.groups.empty());
}
