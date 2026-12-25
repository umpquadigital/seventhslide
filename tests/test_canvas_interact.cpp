#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/interact.hpp>
#include <seventhslide/layout/editor_html.hpp>
#include <seventhslide/model/rich_text.hpp>

#include <cmath>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using Catch::Approx;
using seventhslide::canvas::AxisTargets;
using seventhslide::canvas::Handle;
using seventhslide::canvas::Rect;
using seventhslide::canvas::clamp_rect;
using seventhslide::canvas::geometry_from_drag;
using seventhslide::canvas::hit_handle;
using seventhslide::canvas::hit_object;
using seventhslide::canvas::k_min_width;
using seventhslide::canvas::nearest_snap;
using seventhslide::canvas::point_in_rect;
using seventhslide::canvas::snap_axis_targets;
using seventhslide::canvas::snap_rect;
using seventhslide::geom::CanvasSize;
using seventhslide::model::RichLine;
using seventhslide::model::SpanAttrs;
using seventhslide::model::TextSpan;
using seventhslide::model::TextStyle;
using seventhslide::model::apply_attrs_to_all;
using seventhslide::model::apply_attrs_to_selection;
using seventhslide::model::format_editor_object;
using seventhslide::model::parse_editor_lines;
using seventhslide::model::plain_text;
using seventhslide::model::style_at_offset;

namespace {

constexpr CanvasSize k_canvas{1920, 1080};

struct Point {
    double x = 0;
    double y = 0;
};

/// Where the point at ``(fx, fy)`` of ``r`` (shares of its width and height
/// from its top left) is on screen, ``r`` turned clockwise about its centre.
[[nodiscard]] Point on_screen(const Rect& r, double fx, double fy)
{
    const double rad = r.rotation * std::numbers::pi / 180.0;
    const double px = r.w * (fx - 0.5);
    const double py = r.h * (fy - 0.5);
    return {r.x + r.w / 2 + px * std::cos(rad) - py * std::sin(rad),
            r.y + r.h / 2 + px * std::sin(rad) + py * std::cos(rad)};
}

void check_same_place(Point a, Point b)
{
    CHECK(a.x == Approx(b.x).margin(1e-9));
    CHECK(a.y == Approx(b.y).margin(1e-9));
}

} // namespace

TEST_CASE("handles go by their stage names, and an unknown one is none", "[canvas][interact]")
{
    REQUIRE(seventhslide::canvas::from_string<Handle>("nw") == Handle::NW);
    REQUIRE(seventhslide::canvas::from_string<Handle>("pending") == Handle::Pending);
    REQUIRE(seventhslide::canvas::to_string(Handle::SE) == "se");
    REQUIRE(seventhslide::canvas::from_string<Handle>("nope") == Handle::None);
}

TEST_CASE("hit_handle uses stage pixels of a canvas rect", "[canvas][interact]")
{
    const Rect box{"a", 100, 50, 200, 80};
    const double scale = 0.5;
    // Stage: x=50, y=25, w=100, h=40. N is the top-centre handle.
    REQUIRE(hit_handle(50, 25, box, scale) == Handle::NW);
    REQUIRE(hit_handle(100, 25, box, scale) == Handle::N);
    REQUIRE(hit_handle(150, 25, box, scale) == Handle::NE);
    REQUIRE(hit_handle(0, 0, box, scale) == Handle::None);
}

TEST_CASE("hit_object walks front to back", "[canvas][interact]")
{
    const std::vector<Rect> objects{
        {"back", 0, 0, 200, 200},
        {"front", 50, 50, 40, 40},
    };
    REQUIRE(hit_object(60, 60, objects)->id == "front");
    REQUIRE(hit_object(10, 10, objects)->id == "back");
    REQUIRE(hit_object(400, 400, objects) == nullptr);
}

TEST_CASE("clamp_rect keeps a sliver on canvas", "[canvas][interact]")
{
    const auto out = clamp_rect(Rect{"", -500, 10, 40, 40}, k_canvas);
    REQUIRE(out.x + out.w == Approx(20));
    REQUIRE(out.w == Approx(k_min_width));

    const auto held = [](double x, double y) {
        const auto r = clamp_rect(Rect{"", x, y, 60, 30}, k_canvas);
        CHECK(r.w == Approx(60));
        CHECK(r.h == Approx(30));
        return Point{r.x, r.y};
    };
    check_same_place(held(-500, -500), {-40, -10});
    check_same_place(held(5000, 5000), {1900, 1060});
    check_same_place(held(-40, 1060), {-40, 1060});
}

TEST_CASE("geometry_from_drag move and west-resize match the JS editor", "[canvas][interact]")
{
    const Rect start{"box", 100, 80, 200, 100};
    const auto moved = geometry_from_drag(Handle::Move, start, 15, -10, k_canvas);
    REQUIRE(moved.x == Approx(115));
    REQUIRE(moved.y == Approx(70));
    REQUIRE(moved.w == Approx(200));

    const auto west = geometry_from_drag(Handle::W, start, 30, 0, k_canvas);
    REQUIRE(west.x == Approx(130));
    REQUIRE(west.w == Approx(170));

    // Past the least size, the corner opposite the dragged one stays.
    const auto from_nw = geometry_from_drag(Handle::NW, start, 500, 500, k_canvas);
    check_same_place({from_nw.w, from_nw.h}, {40, 24});
    check_same_place({from_nw.x, from_nw.y}, {260, 156});
    const auto from_se = geometry_from_drag(Handle::SE, start, -500, -500, k_canvas);
    check_same_place({from_se.w, from_se.h}, {40, 24});
    check_same_place({from_se.x, from_se.y}, {100, 80});
}

TEST_CASE("A side dragged nowhere leaves the box exactly as it is", "[canvas][interact]")
{
    // Sizes a share of the canvas gives, whose edges do not come out even.
    const Rect box{"b", 556.8, 313.2, 806.4, 453.6};
    CHECK(geometry_from_drag(Handle::W, box, 0, 5, k_canvas) == box);
    CHECK(geometry_from_drag(Handle::N, box, 5, 0, k_canvas) == box);
}

TEST_CASE("A move keeps a small box's size", "[canvas][interact]")
{
    // Thinner and shorter than a resize may make it, as a drawn stroke can be.
    const Rect stroke{"s", 100, 100, 30, 8};

    const auto moved = geometry_from_drag(Handle::Move, stroke, 15, -10, k_canvas);
    CHECK(moved.x == Approx(115));
    CHECK(moved.y == Approx(90));
    CHECK(moved.w == Approx(30));
    CHECK(moved.h == Approx(8));

    // Held at the canvas edge, it is still its size.
    const auto held = geometry_from_drag(Handle::Move, stroke, -5000, 0, k_canvas);
    CHECK(held.x + held.w == Approx(20));
    CHECK(held.w == Approx(30));
    CHECK(held.h == Approx(8));

    const auto snapped = snap_rect(stroke, Handle::Move, AxisTargets{{95}, {}}, k_canvas, true);
    CHECK(snapped.rect.x == Approx(95));
    CHECK(snapped.rect.w == Approx(30));
    CHECK(snapped.rect.h == Approx(8));
    const auto unsnapped = snap_rect(stroke, Handle::Move, AxisTargets{}, k_canvas, false);
    CHECK(unsnapped.rect == stroke);
}

TEST_CASE("A resize does not stretch a side thinner than the minimum", "[canvas][interact]")
{
    const Rect line{"l", 100, 100, 200, 8};

    const auto wider = geometry_from_drag(Handle::E, line, 50, 0, k_canvas);
    CHECK(wider.w == Approx(250));
    CHECK(wider.h == Approx(8));
    const auto snapped = snap_rect(wider, Handle::E, AxisTargets{{352}, {}}, k_canvas, true);
    CHECK(snapped.rect.w == Approx(252));
    CHECK(snapped.rect.h == Approx(8));

    // By its corner, the end of a line is dragged along it.
    const auto corner = geometry_from_drag(Handle::SE, line, 5, 0, k_canvas);
    CHECK(corner.w == Approx(205));
    CHECK(corner.h == Approx(8));

    const auto taller = geometry_from_drag(Handle::S, line, 0, 4, k_canvas);
    CHECK(taller.w == Approx(200));
    CHECK(taller.h == Approx(12));
    // Made thinner, it stops at what it was.
    const auto thinner = geometry_from_drag(Handle::N, line, 0, 6, k_canvas);
    CHECK(thinner.y == Approx(100));
    CHECK(thinner.h == Approx(8));

    // A standing stroke dragged down by its corner, its right side near a guide.
    const Rect stroke{"s", 100, 100, 8, 250};
    const auto snapped_corner =
        snap_rect(stroke, Handle::SE, AxisTargets{{103}, {}}, k_canvas, true);
    CHECK(snapped_corner.v_guide == Approx(103));
    CHECK(snapped_corner.rect.x == Approx(100));
    CHECK(snapped_corner.rect.w == Approx(8));
}

TEST_CASE("A rotated box resizes along its own sides", "[canvas][interact]")
{
    // A quarter turn clockwise: its top side faces right on screen, so the
    // handle drawn there is N.
    const Rect box{"r", 400, 300, 100, 50, 90};
    const Point north = on_screen(box, 0.5, 0);
    REQUIRE(hit_handle(north.x, north.y, box, 1.0) == Handle::N);

    // Dragged 30 to the right, it grows 30 across the screen; its bottom side
    // stays where it was and the top side follows the pointer.
    const auto grown = geometry_from_drag(Handle::N, box, 30, 0, k_canvas);
    CHECK(grown.w == Approx(100));
    CHECK(grown.h == Approx(80));
    CHECK(grown.rotation == Approx(90));
    check_same_place(on_screen(grown, 0.5, 1), on_screen(box, 0.5, 1));
    check_same_place(on_screen(grown, 0.5, 0), Point{north.x + 30, north.y});

    // Dragged along that side, it keeps its size and place.
    const auto along = geometry_from_drag(Handle::N, box, 0, 30, k_canvas);
    CHECK(along.x == Approx(box.x).margin(1e-9));
    CHECK(along.y == Approx(box.y).margin(1e-9));
    CHECK(along.w == Approx(box.w));
    CHECK(along.h == Approx(box.h).margin(1e-9));

    // At 45 degrees a corner follows the pointer and the opposite corner stays.
    const Rect tilted{"t", 400, 300, 120, 60, 45};
    const Point se = on_screen(tilted, 1, 1);
    const auto pulled = geometry_from_drag(Handle::SE, tilted, 20, 10, k_canvas);
    check_same_place(on_screen(pulled, 0, 0), on_screen(tilted, 0, 0));
    check_same_place(on_screen(pulled, 1, 1), Point{se.x + 20, se.y + 10});

    // Pushed past its minimum width, the far side still stays.
    const Rect slim{"m", 400, 300, 100, 50, 30};
    const double rad = 30 * std::numbers::pi / 180.0;
    const auto pinched =
        geometry_from_drag(Handle::W, slim, 200 * std::cos(rad), 200 * std::sin(rad), k_canvas);
    CHECK(pinched.w == Approx(k_min_width));
    CHECK(pinched.h == Approx(50));
    check_same_place(on_screen(pinched, 1, 0.5), on_screen(slim, 1, 0.5));
}

TEST_CASE("A rotated box's resize does not snap", "[canvas][interact]")
{
    // Its unturned right and bottom sides (500, 350) are within reach of the
    // guides, but they are not where its sides are on screen.
    const Rect box{"r", 400, 300, 100, 50, 30};
    const auto s = snap_rect(box, Handle::SE, AxisTargets{{502}, {352}}, k_canvas, true);
    CHECK(s.rect == box);
    CHECK(s.v_guide == Approx(-1));
    CHECK(s.h_guide == Approx(-1));
}

TEST_CASE("snap_rect move snaps left edge to a sibling", "[canvas][interact]")
{
    const std::vector<Rect> objects{{"a", 40, 10, 80, 40}, {"b", 200, 10, 80, 40}};
    const auto targets = snap_axis_targets(k_canvas, objects, {"b"});
    Rect moving{"b", 45, 10, 80, 40};
    const auto snapped = snap_rect(moving, Handle::Move, targets, k_canvas, true);
    REQUIRE(snapped.v_guide == Approx(40));
    REQUIRE(snapped.rect.x == Approx(40));
}

TEST_CASE("snap_axis_targets lists the canvas edges and centre first", "[canvas][interact]")
{
    const std::vector<Rect> objects{{"a", 100, 50, 200, 40}, {"skip", 7, 7, 10, 10}};
    const auto targets = snap_axis_targets(k_canvas, objects, {"skip"});
    CHECK(targets.xs == std::vector<double>{0, 960, 1920, 100, 200, 300});
    CHECK(targets.ys == std::vector<double>{0, 540, 1080, 50, 70, 90});

    // An unset canvas falls back to the reference size, as clamp_rect does.
    const auto fallback = snap_axis_targets(CanvasSize{0, 0}, {}, {});
    CHECK(fallback.xs == std::vector<double>{0, 960, 1920});
    CHECK(fallback.ys == std::vector<double>{0, 540, 1080});
}

TEST_CASE("snap_rect meets the canvas edges", "[canvas][interact]")
{
    const auto targets = snap_axis_targets(k_canvas, {}, {});
    struct Expect {
        Rect rect;
        Handle handle;
        double x, y, w, h, v_guide, h_guide;
    };
    const Expect cases[] = {
        // Moving: the left and top edges meet 0, the right and bottom the far
        // sides, and the size holds.
        {{"b", 6, -4, 200, 100}, Handle::Move, 0, 0, 200, 100, 0, 0},
        {{"b", 1725, 984, 200, 100}, Handle::Move, 1720, 980, 200, 100, 1920, 1080},
        // Resizing: the dragged edge meets the canvas side and the other holds.
        {{"b", 100, 100, 1814, 100}, Handle::E, 100, 100, 1820, 100, 1920, -1},
        {{"b", 7, 100, 293, 100}, Handle::W, 0, 100, 300, 100, 0, -1},
        {{"b", 100, -6, 200, 306}, Handle::N, 100, 0, 200, 300, -1, 0},
        {{"b", 100, 500, 200, 572}, Handle::S, 100, 500, 200, 580, -1, 1080},
    };
    for (const auto& c : cases) {
        INFO(to_string(c.handle) << " from x " << c.rect.x << " y " << c.rect.y);
        const auto s = snap_rect(c.rect, c.handle, targets, k_canvas, true);
        CHECK(s.rect.x == Approx(c.x));
        CHECK(s.rect.y == Approx(c.y));
        CHECK(s.rect.w == Approx(c.w));
        CHECK(s.rect.h == Approx(c.h));
        CHECK(s.v_guide == Approx(c.v_guide));
        CHECK(s.h_guide == Approx(c.h_guide));
    }

    // A sibling closer than the canvas edge still wins; at an equal distance
    // the canvas edge does.
    const std::vector<Rect> objects{{"a", 8, 400, 80, 40}};
    const auto with_sibling = snap_axis_targets(k_canvas, objects, {});
    const auto nearer =
        snap_rect(Rect{"b", 6, 200, 80, 40}, Handle::Move, with_sibling, k_canvas, true);
    CHECK(nearer.v_guide == Approx(8));
    CHECK(nearer.rect.x == Approx(8));
    const auto tie = snap_rect(Rect{"b", 4, 200, 80, 40}, Handle::Move, with_sibling, k_canvas, true);
    CHECK(tie.v_guide == Approx(0));
    CHECK(tie.rect.x == Approx(0));
}

TEST_CASE("snap_rect moves only the edges a handle holds", "[canvas][interact]")
{
    // Edges: left 100, right 300, top 100, bottom 200. Every guide is within
    // the snap distance of one edge.
    const Rect box{"b", 100, 100, 200, 100};
    const AxisTargets targets{{97, 304}, {96, 203}};
    struct Expect {
        Handle handle;
        double x, y, w, h, v_guide, h_guide;
    };
    const Expect cases[] = {
        {Handle::N, 100, 96, 200, 104, -1, 96},
        {Handle::S, 100, 100, 200, 103, -1, 203},
        {Handle::E, 100, 100, 204, 100, 304, -1},
        {Handle::W, 97, 100, 203, 100, 97, -1},
        {Handle::NE, 100, 96, 204, 104, 304, 96},
        {Handle::NW, 97, 96, 203, 104, 97, 96},
        {Handle::SE, 100, 100, 204, 103, 304, 203},
        {Handle::SW, 97, 100, 203, 103, 97, 203},
        // Moving keeps the size; on each axis the closest edge wins.
        {Handle::Move, 97, 103, 200, 100, 97, 203},
        {Handle::Pending, 97, 103, 200, 100, 97, 203},
        {Handle::None, 97, 103, 200, 100, 97, 203},
    };
    for (const auto& c : cases) {
        INFO(to_string(c.handle));
        const auto s = snap_rect(box, c.handle, targets, k_canvas, true);
        CHECK(s.rect.x == Approx(c.x));
        CHECK(s.rect.y == Approx(c.y));
        CHECK(s.rect.w == Approx(c.w));
        CHECK(s.rect.h == Approx(c.h));
        CHECK(s.v_guide == Approx(c.v_guide));
        CHECK(s.h_guide == Approx(c.h_guide));
    }

    // The centre snaps too, and on a tie the earlier edge (start, centre,
    // end) wins.
    const auto centred = snap_rect(box, Handle::Move, AxisTargets{{198}, {}}, k_canvas, true);
    CHECK(centred.rect.x == Approx(98));
    CHECK(centred.v_guide == Approx(198));
    const auto tie = snap_rect(box, Handle::Move, AxisTargets{{95, 305}, {}}, k_canvas, true);
    CHECK(tie.rect.x == Approx(95));
    // A resize still keeps its minimum size.
    // Right edge 145 snaps to 138, which would leave 38.
    const Rect thin{"t", 100, 100, 45, 30};
    const auto pinched = snap_rect(thin, Handle::E, AxisTargets{{138}, {}}, k_canvas, true);
    CHECK(pinched.v_guide == Approx(138));
    CHECK(pinched.rect.w == Approx(40));
}

TEST_CASE("A west or north edge snapped at the minimum size keeps the opposite edge",
          "[canvas][interact]")
{
    // At its narrowest and shortest: right edge 140, bottom edge 124. The
    // guides are within the snap distance of the west and north edges, but
    // inside the box's minimum size.
    const Rect box{"b", 100, 100, 40, 24};
    const AxisTargets targets{{105}, {104}};

    const auto west = snap_rect(box, Handle::W, targets, k_canvas, true);
    CHECK(west.rect.x + west.rect.w == Approx(140));
    CHECK(west.rect.w == Approx(40));

    const auto north = snap_rect(box, Handle::N, targets, k_canvas, true);
    CHECK(north.rect.y + north.rect.h == Approx(124));
    CHECK(north.rect.h == Approx(24));

    const auto corner = snap_rect(box, Handle::NW, targets, k_canvas, true);
    CHECK(corner.rect.x + corner.rect.w == Approx(140));
    CHECK(corner.rect.y + corner.rect.h == Approx(124));
}

TEST_CASE("nearest_snap prefers the first equally close target", "[canvas][interact]")
{
    REQUIRE(*nearest_snap(10, {0, 10, 20}, 5) == Approx(10));
    REQUIRE_FALSE(nearest_snap(10, {0, 20}, 5).has_value());
}

TEST_CASE("apply_attrs_to_selection splits and restyles the middle run", "[model][rich_text][canvas]")
{
    const std::vector<RichLine> lines{RichLine{TextSpan{"Hello world", TextStyle{}}}};
    SpanAttrs attrs;
    attrs.bold = true;
    const auto out = apply_attrs_to_selection(lines, 6, 11, attrs).front();
    REQUIRE(out.size() == 2);
    REQUIRE(out[0].text == "Hello ");
    REQUIRE_FALSE(out[0].style.bold);
    REQUIRE(out[1].text == "world");
    REQUIRE(out[1].style.bold);
}

TEST_CASE("apply_attrs_to_selection merges runs that end up alike", "[model][rich_text][canvas]")
{
    const TextStyle bold{.bold = true};
    const std::vector<RichLine> lines{
        RichLine{TextSpan{"Hello ", bold}, TextSpan{"big ", {}}, TextSpan{"world", bold}}};
    SpanAttrs attrs;
    attrs.bold = true;

    // Bolding the plain middle leaves one bold run, not three.
    const auto merged = apply_attrs_to_selection(lines, 6, 10, attrs);
    REQUIRE(merged == std::vector<RichLine>{RichLine{TextSpan{"Hello big world", bold}}});

    // A range across runs restyles only its own bytes.
    attrs.bold = false;
    const auto cut = apply_attrs_to_selection(merged, 3, 12, attrs);
    REQUIRE(cut
            == std::vector<RichLine>{
                RichLine{TextSpan{"Hel", bold}, TextSpan{"lo big wo", {}}, TextSpan{"rld", bold}}});
}

TEST_CASE("apply_attrs_to_selection sets only a family and colour the markup reads back",
          "[model][rich_text][canvas]")
{
    const std::vector<RichLine> lines{RichLine{TextSpan{"Hello", TextStyle{}}}};
    const auto styled = [&](const SpanAttrs& attrs) {
        const auto out = apply_attrs_to_selection(lines, 0, 5, attrs);
        // What is set survives being stored: no tag comes back as text.
        const auto stored = seventhslide::model::format_markup_lines(out);
        const auto read = seventhslide::model::parse_markup_lines(stored);
        REQUIRE(read.size() == 1);
        REQUIRE(plain_text(read.front()) == "Hello");
        REQUIRE(read.front().front().style.font_family == out.front().front().style.font_family);
        return out.front().front().style;
    };
    const auto family = [&](std::string name) {
        SpanAttrs attrs;
        attrs.font_family = std::move(name);
        return styled(attrs).font_family;
    };
    const auto colour = [&](std::string value) {
        SpanAttrs attrs;
        attrs.color = std::move(value);
        return styled(attrs).color;
    };

    REQUIRE(family("Open Sans Light") == "Open Sans Light");
    REQUIRE(family(std::string(64, 'a')) == std::string(64, 'a'));
    REQUIRE(family("The \"Best\" Sans") == "The \"Best\" Sans");
    REQUIRE(family(std::string(65, 'a')).empty());
    REQUIRE(family("A>B").empty());
    REQUIRE(family("A&B").empty());
    REQUIRE(family("A<B").empty());
    REQUIRE(family("\"Quoted\"").empty());
    REQUIRE(family(" Padded").empty());

    REQUIRE(colour("#FF8800") == "#FF8800");
    REQUIRE(colour("#80ff8800") == "#80ff8800");
    REQUIRE(colour("ff8800") == "ff8800");
    REQUIRE(colour("#ff88").size() == 5);
    REQUIRE(colour("#12345").empty());
    REQUIRE(colour("red").empty());
    REQUIRE(colour("#ff8800>").empty());

    // A refused value leaves the one already set.
    SpanAttrs both{.color = "#112233", .font_family = "Open Sans"};
    const auto set = apply_attrs_to_selection(lines, 0, 5, both);
    SpanAttrs bad{.color = "#1234567", .font_family = std::string(65, 'b')};
    const auto kept = apply_attrs_to_selection(set, 0, 5, bad);
    REQUIRE(kept == set);
}

TEST_CASE("apply_attrs_to_selection crosses a newline", "[model][rich_text][canvas]")
{
    std::vector<RichLine> lines{{TextSpan{"AB", {}}}, {TextSpan{"CD", {}}}};
    SpanAttrs attrs;
    attrs.italic = true;
    // "AB\nCD" - select from B through C (bytes 1..4)
    const auto out = apply_attrs_to_selection(lines, 1, 4, attrs);
    REQUIRE(plain_text(out[0]) == "AB");
    REQUIRE_FALSE(out[0][0].style.italic);
    REQUIRE(out[0][1].style.italic);
    REQUIRE(out[0][1].text == "B");
    REQUIRE(out[1][0].style.italic);
    REQUIRE(out[1][0].text == "C");
    REQUIRE_FALSE(out[1][1].style.italic);

    // A line with no words between them is left as it is, and no lines at all
    // are one empty one.
    const std::vector<RichLine> apart{{TextSpan{"AB", {}}}, {}, {TextSpan{"CD", {}}}};
    const TextStyle italic{.italic = true};
    REQUIRE(apply_attrs_to_selection(apart, 0, 6, attrs)
            == std::vector<RichLine>{{TextSpan{"AB", italic}}, {}, {TextSpan{"CD", italic}}});
    REQUIRE(apply_attrs_to_selection({}, 0, 1, attrs) == std::vector<RichLine>{{TextSpan{}}});
}

TEST_CASE("apply_attrs_to_all styles every line, one with no words too", "[model][rich_text][canvas]")
{
    const TextStyle bold{.bold = true};
    const TextStyle both{.bold = true, .italic = true};
    const TextStyle italic{.italic = true};
    const SpanAttrs attrs{.italic = true};
    REQUIRE(apply_attrs_to_all({{TextSpan{"A", bold}, TextSpan{"B", {}}}, {}, {TextSpan{"", bold}}}, attrs)
            == std::vector<RichLine>{{TextSpan{"A", both}, TextSpan{"B", italic}},
                                     {TextSpan{"", italic}},
                                     {TextSpan{"", both}}});
    REQUIRE(apply_attrs_to_all({}, attrs) == std::vector<RichLine>{{TextSpan{"", italic}}});
}

TEST_CASE("parse_editor_lines applies box flags only when markup is plain", "[model][rich_text][canvas]")
{
    const auto plain = parse_editor_lines("Hi", true, false, false);
    REQUIRE(plain[0][0].style.bold);
    const auto marked = parse_editor_lines("<i>Hi</i>", true, false, false);
    REQUIRE(marked[0][0].style.italic);
    REQUIRE_FALSE(marked[0][0].style.bold);

    // An empty line goes with the others.
    const TextStyle bold{.bold = true};
    REQUIRE(parse_editor_lines("a\n", true, false, false)
            == std::vector<RichLine>{{TextSpan{"a", bold}}, {TextSpan{"", bold}}});
    REQUIRE(parse_editor_lines("<b>a</b>\n", true, true, true)
            == std::vector<RichLine>{{TextSpan{"a", bold}}, {TextSpan{}}});
}

TEST_CASE("format_editor_object keeps uniform flags off the markup", "[model][rich_text][canvas]")
{
    TextStyle bold;
    bold.bold = true;
    const auto uniform = format_editor_object({{TextSpan{"Hi", bold}}});
    REQUIRE(uniform.text == "Hi");
    REQUIRE(uniform.bold);
    REQUIRE_FALSE(uniform.mixed);

    TextStyle sized = bold;
    sized.size_pct = 80;
    const auto mixed = format_editor_object({{TextSpan{"Hi", sized}}});
    REQUIRE(mixed.mixed);
    REQUIRE_FALSE(mixed.bold);
    REQUIRE(mixed.text.find("<size=80>") != std::string::npos);
}

TEST_CASE("format_editor_object keeps the style of a box with no words", "[model][rich_text][canvas]")
{
    const auto empty = format_editor_object(parse_editor_lines("", true, false, true));
    CHECK(empty.text.empty());
    CHECK(empty.bold);
    CHECK_FALSE(empty.italic);
    CHECK(empty.underline);
    CHECK_FALSE(empty.mixed);

    // A paragraph's format is written as markup; an empty line's bold is not,
    // so the box's flag keeps it.
    TextStyle centred;
    centred.bold = true;
    centred.line.align = "center";
    const auto paragraph = format_editor_object({{TextSpan{"", centred}}});
    CHECK(paragraph.mixed);
    CHECK(paragraph.bold);
    const auto back = parse_editor_lines(paragraph.text, paragraph.bold, false, false);
    CHECK(back[0][0].style.bold);
    CHECK(back[0][0].style.line.align == "center");

    // Where there are words, theirs is the style, not a blank line's above.
    TextStyle bold;
    bold.bold = true;
    const auto words = format_editor_object({{TextSpan{"", bold}}, {TextSpan{"Hi", {}}}});
    CHECK_FALSE(words.bold);
    CHECK_FALSE(words.mixed);
}

TEST_CASE("style_at_offset reads the run under the caret", "[model][rich_text][canvas]")
{
    TextStyle red;
    red.color = "#ff0000";
    const std::vector<RichLine> lines{{TextSpan{"Hi", {}}, TextSpan{" there", red}}};
    REQUIRE(style_at_offset(lines, 0).color.empty());
    REQUIRE(style_at_offset(lines, 3).color == "#ff0000");

    // "ab", an empty line, "c": the run of the character after the caret, at
    // a line's end the line's last run, past the text the last of all.
    const TextStyle blue{.color = "#0000ff"};
    const TextStyle green{.color = "#00ff00"};
    const std::vector<RichLine> three{{TextSpan{"a", red}, TextSpan{"b", blue}}, {}, {TextSpan{"c", green}}};
    const std::vector<TextStyle> expected{red, blue, blue, {}, green, green, green};
    for (std::size_t at = 0; at < expected.size(); ++at) {
        CAPTURE(at);
        CHECK(style_at_offset(three, at) == expected[at]);
    }
    CHECK(style_at_offset(three, std::string::npos) == green);
    CHECK(style_at_offset({}, 0) == TextStyle{});
}

TEST_CASE("editor_html keeps blank lines as Qt empty paragraphs", "[layout][editor_html]")
{
    const std::vector<RichLine> lines{{TextSpan{"Hi", {}}}, {TextSpan{"", {}}}};
    seventhslide::layout::EditorHtmlOptions opts{.font_size = 48, .stage_scale = 1};
    const auto html = seventhslide::layout::editor_html(lines, opts);
    REQUIRE(html.find("-qt-paragraph-type:empty") != std::string::npos);
    REQUIRE(html.find("Hi") != std::string::npos);
    REQUIRE(html.find("white-space:pre-wrap") != std::string::npos);
}

TEST_CASE("editor_html writes a family and colour as entities inside its attributes",
          "[layout][editor_html]")
{
    TextStyle style{.color = "#ff0000\"><b", .font_family = "Bad\" onclick=\"x<b>&"};
    const std::vector<RichLine> lines{{TextSpan{"Hi", style}}, {TextSpan{"", style}}};
    seventhslide::layout::EditorHtmlOptions opts;
    const auto html = seventhslide::layout::editor_html(lines, opts);
    REQUIRE(html.find("Bad&quot; onclick=&quot;x&lt;b&gt;&amp;") != std::string::npos);
    REQUIRE(html.find("#ff0000&quot;&gt;&lt;b") != std::string::npos);
    REQUIRE(html.find("onclick=\"") == std::string::npos);
    REQUIRE(html.find("x<b>") == std::string::npos);
    REQUIRE(html.find("\"><b;") == std::string::npos);
}

TEST_CASE("point_in_rect is inclusive on the far edge", "[canvas][interact]")
{
    const Rect r{"", 10, 10, 20, 20};
    REQUIRE(point_in_rect(10, 10, r));
    REQUIRE(point_in_rect(30, 30, r));
    REQUIRE_FALSE(point_in_rect(30.1, 20, r));
}
