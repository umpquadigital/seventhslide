// The element model is what a resolved theme's body boxes come from.

#include <catch2/catch_test_macros.hpp>

#include "theme_test_helpers.hpp"

#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include <vector>

using seventhslide::canvas::MediaArea;
using seventhslide::model::ContentKind;
using seventhslide::model::OutputConfig;
using seventhslide::theme::ElementBinding;
using seventhslide::theme::ThemeSelection;
namespace theme = seventhslide::theme;
namespace th = seventhslide::test;

namespace {

[[nodiscard]] OutputConfig with_design(const theme::ElementSet& set)
{
    OutputConfig oc;
    th::use_design(oc, set);
    return oc;
}

/// ``oc``'s look for content of ``kind``: its kind of theme's design.
[[nodiscard]] theme::ResolvedTheme resolved(const OutputConfig& oc,
                                            ContentKind kind = ContentKind::Song)
{
    ThemeSelection sel;
    sel.kind = kind;
    return theme::resolve_theme(oc, sel, theme::resolve_theme_ids(oc, sel));
}

}  // namespace

TEST_CASE("the element model places the song body", "[theme][elements][projection]")
{
    auto set = theme::default_elements();
    auto* lyrics = &th::element_in(set.song, "te_lyrics");
    lyrics->object.x = 400.4;   // rounded, not truncated
    lyrics->object.y = 250.6;
    lyrics->object.w = 1000.0;
    lyrics->object.h = 600.0;
    lyrics->object.font_size = 60;
    lyrics->object.bold = true;
    lyrics->object.text_align = "left";
    lyrics->object.vertical_align = "top";
    lyrics->object.line_height = 1.45;
    lyrics->object.font_color = "#12ab34";
    lyrics->body.other_lines.color = "#404040";
    lyrics->body.active_line.size = 52;
    lyrics->body.active_line.bold = false;
    lyrics->body.show_chords = true;
    lyrics->body.chords = {.size_pct = 90, .gap_pct = 20, .color = "#00ccff"};
    lyrics->body.chord_shapes = seventhslide::theme::ChordShapes::Capo;

    const auto theme = resolved(with_design(set));
    const auto& song = theme.song;

    REQUIRE(song.x == 400);
    REQUIRE(song.y == 251);
    REQUIRE(song.width == 1000);
    REQUIRE(song.height == 600);
    REQUIRE(song.font_size == 60);
    REQUIRE(song.bold);
    REQUIRE(song.align == "left");
    REQUIRE(song.valign == "top");
    REQUIRE(song.line_height == 1.45);
    REQUIRE(song.color == "#12ab34");
    REQUIRE(static_cast<const theme::BodyOptions&>(song) == lyrics->body);
    // Over the box: the active line keeps the box's family and colour.
    const auto active = seventhslide::canvas::painted_type(song, song.active_line);
    REQUIRE(active.size == 52);
    REQUIRE_FALSE(active.bold);
    REQUIRE(active.color == "#12ab34");
    const auto others = seventhslide::canvas::painted_type(song, song.other_lines);
    REQUIRE(others.size == 60);
    REQUIRE(others.bold);
    REQUIRE(others.color == "#404040");
    REQUIRE(song.shown);
}

TEST_CASE("a body element that is not there turns its body off", "[theme][elements][projection]")
{
    theme::ElementSet empty;
    empty.canvas = {1920, 1080};
    const auto theme = resolved(with_design(empty));
    REQUIRE_FALSE(theme.song.shown);
    REQUIRE_FALSE(theme.bible.shown);
    REQUIRE_FALSE(theme.video.enabled);
    REQUIRE_FALSE(theme.image.enabled);
    REQUIRE_FALSE(theme.web.enabled);
}

TEST_CASE("media areas come from their elements", "[theme][elements][projection]")
{
    theme::ElementSet set;
    set.canvas = {1920, 1080};
    const auto area = [](std::vector<theme::Element>& elements, ElementBinding binding,
                         const char* id, double x, double y, double w, double h) {
        auto element =
            theme::make_element(seventhslide::freeform::ObjectType::Image, binding, id, {1920, 1080});
        element.object.x = x;
        element.object.y = y;
        element.object.w = w;
        element.object.h = h;
        element.object.object_fit = "cover";
        elements.push_back(element);
    };
    area(set.video, ElementBinding::VideoArea, "te_video", 10, 20, 800, 450);
    area(set.image, ElementBinding::ImageArea, "te_image", 100.4, 199.6, 640, 360);
    area(set.web, ElementBinding::WebArea, "te_web", 960, 0, 960, 1080);

    const auto theme = resolved(with_design(set), ContentKind::Image);
    CHECK(static_cast<const MediaArea&>(theme.video)
          == MediaArea{.x = 10, .y = 20, .width = 800, .height = 450});
    // Designer positions land on whole pixels.
    CHECK(static_cast<const MediaArea&>(theme.image)
          == MediaArea{.x = 100, .y = 200, .width = 640, .height = 360});
    CHECK(static_cast<const MediaArea&>(theme.web)
          == MediaArea{.x = 960, .y = 0, .width = 960, .height = 1080});
    CHECK(theme.image.fit == "cover");
    CHECK(theme.web.fit == "cover");
}
