#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/interact.hpp>
#include <seventhslide/canvas/layout.hpp>
#include <seventhslide/canvas/object_list.hpp>

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

using Catch::Approx;
using seventhslide::canvas::Align;
using seventhslide::canvas::AxisTargets;
using seventhslide::canvas::Distribute;
using seventhslide::canvas::FlipAxis;
using seventhslide::canvas::Handle;
using seventhslide::canvas::Rect;
using seventhslide::canvas::aabb;
using seventhslide::canvas::align_rects;
using seventhslide::canvas::distribute_rects;
using seventhslide::canvas::flip_rects;
using seventhslide::canvas::geometry_from_drag_many;
using seventhslide::canvas::hit_marquee;
using seventhslide::canvas::normalized_rect;
using seventhslide::canvas::nudge_rects;
using seventhslide::canvas::point_in_rect;
using seventhslide::canvas::rects_intersect;
using seventhslide::canvas::snap_axis_targets;
using seventhslide::canvas::snap_many;
using seventhslide::canvas::union_bounds;
using seventhslide::geom::CanvasSize;

namespace {

constexpr CanvasSize k_canvas{1920, 1080};

}  // namespace

TEST_CASE("normalized_rect flips negative extents", "[canvas][layout]")
{
    const auto box = normalized_rect(Rect{"", 100, 80, -40, -20});
    REQUIRE(box.x == Approx(60));
    REQUIRE(box.y == Approx(60));
    REQUIRE(box.w == Approx(40));
    REQUIRE(box.h == Approx(20));
}

TEST_CASE("aabb of a 90-degree box is the swapped extents", "[canvas][layout]")
{
    const Rect box{"r", 100, 40, 80, 20, 90};
    const auto bounds = aabb(box);
    REQUIRE(bounds.rotation == Approx(0));
    REQUIRE(bounds.w == Approx(20));
    REQUIRE(bounds.h == Approx(80));
    REQUIRE(bounds.x + bounds.w * 0.5 == Approx(140));
    REQUIRE(bounds.y + bounds.h * 0.5 == Approx(50));
}

TEST_CASE("aabb of a leaning box takes both sides into each extent", "[canvas][layout]")
{
    const auto leaning = aabb(Rect{"r", 100, 40, 80, 20, 30});
    const double cos30 = std::sqrt(3.0) / 2.0;
    CHECK(leaning.w == Approx(80 * cos30 + 10));
    CHECK(leaning.h == Approx(40 + 20 * cos30));
    CHECK(leaning.x + leaning.w * 0.5 == Approx(140));
    CHECK(leaning.y + leaning.h * 0.5 == Approx(50));
}

TEST_CASE("union_bounds covers every member", "[canvas][layout]")
{
    const auto box = union_bounds({{"a", 10, 20, 30, 40}, {"b", 50, 5, 10, 10}});
    REQUIRE(box.x == Approx(10));
    REQUIRE(box.y == Approx(5));
    REQUIRE(box.w == Approx(50));
    REQUIRE(box.h == Approx(55));
}

TEST_CASE("hit_marquee returns front-most first", "[canvas][layout]")
{
    const std::vector<Rect> objects{{"back", 0, 0, 100, 100}, {"front", 40, 40, 20, 20}};
    const auto ids = hit_marquee(Rect{"", 30, 30, 30, 30}, objects);
    REQUIRE(ids == std::vector<std::string>{"front", "back"});
    REQUIRE(hit_marquee(Rect{"", 200, 200, 10, 10}, objects).empty());
}

TEST_CASE("list_select picks every member of a touched group", "[canvas][layout]")
{
    std::vector<seventhslide::canvas::Object> list(4);
    for (std::size_t i = 0; i < list.size(); ++i) {
        list[i].id = std::string(1, "abcd"[i]);
        list[i].group_id = std::vector<std::string>{"g1", "g1", "", "g2"}[i];
    }
    const auto picked = [&list](const std::vector<std::string>& ids) {
        std::vector<std::string> selection;
        seventhslide::canvas::list_select(list, selection, ids, false);
        return selection;
    };
    CHECK(picked({"a"}) == std::vector<std::string>{"a", "b"});
    CHECK(picked({"c"}) == std::vector<std::string>{"c"});
    CHECK(picked({"d", "a"}) == std::vector<std::string>{"a", "b", "d"});
    CHECK(picked({"x"}).empty());
    // An id the list holds twice is picked once.
    list[3].id = "c";
    CHECK(picked({"c"}) == std::vector<std::string>{"c"});
}

TEST_CASE("geometry_from_drag_many moves the set as a block", "[canvas][layout]")
{
    const std::vector<Rect> start{{"a", 100, 80, 40, 40}, {"b", 200, 90, 50, 30}};
    const auto moved = geometry_from_drag_many(Handle::Move, start, 15, -10, k_canvas);
    REQUIRE(moved.size() == 2);
    REQUIRE(moved[0].x == Approx(115));
    REQUIRE(moved[0].y == Approx(70));
    REQUIRE(moved[1].x == Approx(215));
    REQUIRE(moved[1].y == Approx(80));
}

TEST_CASE("geometry_from_drag_many scales around the union AABB", "[canvas][layout]")
{
    const std::vector<Rect> start{{"a", 100, 100, 100, 100}, {"b", 300, 100, 100, 100}};
    // Union is 100,100,300x100. East-resize by +100 -> union width 400, scale 4/3.
    const auto next = geometry_from_drag_many(Handle::E, start, 100, 0, k_canvas);
    REQUIRE(next[0].x == Approx(100));
    REQUIRE(next[0].w == Approx(100.0 * 400.0 / 300.0));
    REQUIRE(next[1].x == Approx(100 + (300 - 100) * (400.0 / 300.0)));
    REQUIRE(next[1].w == Approx(100.0 * 400.0 / 300.0));
}

TEST_CASE("A group move, nudge or resize keeps each member's size", "[canvas][layout]")
{
    // Two thin strokes; together they are shorter than a resize may make a box.
    const std::vector<Rect> strokes{{"a", 100, 100, 100, 8}, {"b", 300, 104, 100, 8}};
    const auto same_sizes = [&](const std::vector<Rect>& next) {
        REQUIRE(next.size() == strokes.size());
        for (std::size_t i = 0; i < next.size(); ++i) {
            CHECK(next[i].w == Approx(strokes[i].w));
            CHECK(next[i].h == Approx(strokes[i].h));
        }
    };

    const auto moved = geometry_from_drag_many(Handle::Move, strokes, 15, -10, k_canvas);
    same_sizes(moved);
    CHECK(moved[1].x == Approx(315));
    CHECK(moved[1].y == Approx(94));

    const auto targets = snap_axis_targets(k_canvas, {}, {});
    same_sizes(snap_many(strokes, Handle::Move, targets, k_canvas, true).rects);

    const auto nudged = nudge_rects(strokes, 5, 0, k_canvas);
    same_sizes(nudged);
    CHECK(nudged[0].x == Approx(105));

    // Widening the pair by a corner leaves the strokes' heights and rows alone.
    const auto wider = geometry_from_drag_many(Handle::SE, strokes, 300, 0, k_canvas);
    REQUIRE(wider.size() == 2);
    CHECK(wider[0].h == Approx(8));
    CHECK(wider[1].h == Approx(8));
    CHECK(wider[1].y == Approx(104));
    CHECK(wider[1].x + wider[1].w == Approx(700));
    // Snapped with the pair's bottom near a guide, too.
    const auto snapped = snap_many(wider, Handle::SE, AxisTargets{{}, {107}}, k_canvas, true);
    REQUIRE(snapped.rects.size() == 2);
    CHECK(snapped.h_guide == Approx(107));
    CHECK(snapped.rects[0].h == Approx(8));
    CHECK(snapped.rects[1].h == Approx(8));
}

TEST_CASE("A group resize scales a turned member along its own sides", "[canvas][layout]")
{
    // b is turned a quarter: on screen it spans x 325..375 and y 100..200, so
    // the union is 100..375 across and 100..200 down.
    const std::vector<Rect> start{{"a", 100, 100, 100, 100}, {"b", 300, 125, 100, 50, 90}};
    // Twice as wide.
    const auto next = geometry_from_drag_many(Handle::E, start, 275, 0, k_canvas);
    REQUIRE(next.size() == 2);
    CHECK(next[0].x == Approx(100));
    CHECK(next[0].w == Approx(200));
    CHECK(next[0].h == Approx(100));
    // b's height runs across the screen, so that is what doubles; its centre
    // keeps its share of the union.
    CHECK(next[1].w == Approx(100));
    CHECK(next[1].h == Approx(100));
    CHECK(next[1].x + next[1].w / 2 == Approx(600));
    CHECK(next[1].y + next[1].h / 2 == Approx(150));
    CHECK(next[1].rotation == Approx(90));
}

TEST_CASE("geometry_from_drag_many freezes a locked set", "[canvas][layout]")
{
    std::vector<Rect> start{{"a", 100, 80, 40, 40}, {"b", 200, 90, 50, 30}};
    start[1].locked = true;
    const auto moved = geometry_from_drag_many(Handle::Move, start, 40, 40, k_canvas);
    REQUIRE(moved[0].x == Approx(100));
    REQUIRE(moved[1].x == Approx(200));
}

TEST_CASE("align one object to the canvas, several to the union", "[canvas][layout]")
{
    const Rect frame{"", 0, 0, 1000, 800};
    auto one = align_rects({{"a", 40, 50, 100, 80}}, Align::Left, frame);
    REQUIRE(one[0].x == Approx(0));

    auto two = align_rects({{"a", 40, 10, 20, 20}, {"b", 80, 40, 20, 20}}, Align::Left, frame);
    REQUIRE(two[0].x == Approx(40));
    REQUIRE(two[1].x == Approx(40));

    auto mid = align_rects({{"a", 0, 0, 20, 20}, {"b", 80, 40, 20, 20}}, Align::Middle, frame);
    REQUIRE(mid[0].y == Approx(20));
    REQUIRE(mid[1].y == Approx(20));
}

TEST_CASE("distribute spaces the middle boxes evenly", "[canvas][layout]")
{
    std::vector<Rect> rects{{"a", 0, 0, 50, 20}, {"b", 100, 0, 50, 20}, {"c", 300, 0, 50, 20}};
    const auto next = distribute_rects(rects, Distribute::Horizontal);
    REQUIRE(next[1].x == Approx(150));
    REQUIRE(distribute_rects({{"a", 0, 0, 10, 10}, {"b", 20, 0, 10, 10}}, Distribute::Horizontal)[1]
                .x
            == Approx(20));
}

TEST_CASE("nudge clamps to the canvas overhang", "[canvas][layout]")
{
    auto next = nudge_rects({{"a", 10, 10, 40, 24}}, -1000, 0, CanvasSize{200, 100});
    REQUIRE(next[0].x + next[0].w >= Approx(20));
}

TEST_CASE("flip_rects mirrors around the union centre and toggles flags", "[canvas][layout]")
{
    std::vector<Rect> rects{{"a", 0, 10, 40, 20}, {"b", 80, 10, 40, 20}};
    const auto next = flip_rects(rects, FlipAxis::Horizontal);
    REQUIRE(next[0].x == Approx(80));
    REQUIRE(next[1].x == Approx(0));
    REQUIRE(next[0].flip_h);
    REQUIRE(next[1].flip_h);

    rects[0].rotation = 15;
    const auto spun = flip_rects(rects, FlipAxis::Horizontal);
    REQUIRE(spun[0].rotation == Approx(-15));
    REQUIRE_FALSE(rects_intersect(Rect{"", 0, 0, 10, 10}, Rect{"", 20, 0, 10, 10}));
}

TEST_CASE("point_in_rect follows a clockwise rotation", "[canvas][interact][layout]")
{
    const Rect box{"r", 100, 100, 80, 20, 90};
    REQUIRE(point_in_rect(140, 100, box));
    REQUIRE_FALSE(point_in_rect(170, 110, box));
}

TEST_CASE("snap_many meets the canvas edges with the whole selection", "[canvas][layout]")
{
    const auto targets = snap_axis_targets(k_canvas, {}, {});
    const std::vector<Rect> rects{{"a", 6, 300, 100, 50}, {"b", 206, 400, 100, 50}};

    // Moving: the union's left edge meets 0 and both members shift by the same 6.
    const auto moved = snap_many(rects, Handle::Move, targets, k_canvas, true);
    REQUIRE(moved.rects.size() == 2);
    CHECK(moved.v_guide == Approx(0));
    CHECK(moved.rects[0].x == Approx(0));
    CHECK(moved.rects[1].x == Approx(200));
    CHECK(moved.rects[1].y == Approx(400));

    // Resizing east: the union's right edge meets 1920 and the members scale.
    const std::vector<Rect> wide{{"a", 100, 300, 100, 50}, {"b", 1800, 400, 114, 50}};
    const auto east = snap_many(wide, Handle::E, targets, k_canvas, true);
    REQUIRE(east.rects.size() == 2);
    CHECK(east.v_guide == Approx(1920));
    CHECK(east.rects[0].x == Approx(100));
    CHECK(east.rects[1].x + east.rects[1].w == Approx(1920));
}

TEST_CASE("A selection with a locked box in it does not snap", "[canvas][layout]")
{
    const auto targets = snap_axis_targets(k_canvas, {}, {});
    // Six pixels off the canvas's edge, where an unlocked box snaps.
    Rect locked{"a", 6, 300, 100, 50};
    locked.locked = true;
    for (const std::vector<Rect>& rects : {std::vector<Rect>{locked},
                                           std::vector<Rect>{{"b", 206, 400, 100, 50}, locked}}) {
        for (const Handle handle : {Handle::Move, Handle::W}) {
            const auto snapped = snap_many(rects, handle, targets, k_canvas, true);
            CHECK(snapped.v_guide == -1);
            CHECK(snapped.h_guide == -1);
            CHECK(snapped.rects == rects);
        }
    }
}
