// A destination showing part of its output (an LED wall's tile), and the
// soft edges of projectors blended into one picture: where the part is taken
// from the output's composite, what each pixel's soft edge multiplies it by,
// and how a destination's record keeps them.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/destination_registry.hpp>
#include <seventhslide/render/output_view.hpp>

#include <nlohmann/json.hpp>

#include <QString>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

using seventhslide::render::blend_factors;
using seventhslide::render::BlendFactors;
using seventhslide::render::CanvasRegion;
using seventhslide::render::DestinationRegistry;
using seventhslide::render::EdgeBlend;
using seventhslide::render::fit_view;
using seventhslide::render::OutputView;
using seventhslide::render::PartShown;
using seventhslide::render::PixelRect;
using seventhslide::render::region_pixels;
using seventhslide::render::ViewFit;

namespace {

constexpr double k_cap = 3840.0 * 2160.0;

/// Column ``i`` of ``n`` and row ``j`` of ``m`` of a canvas cut into a grid.
[[nodiscard]] CanvasRegion cell(int i, int n, int j, int m)
{
    return {.left = static_cast<double>(i) / n,
            .top = static_cast<double>(j) / m,
            .right = static_cast<double>(i + 1) / n,
            .bottom = static_cast<double>(j + 1) / m};
}

[[nodiscard]] double area(const ViewFit& f)
{
    return static_cast<double>(f.composite_width) * f.composite_height;
}

[[nodiscard]] bool inside(const PixelRect& r, int w, int h)
{
    return r.x >= 0 && r.y >= 0 && r.width >= 1 && r.height >= 1 && r.x + r.width <= w
           && r.y + r.height <= h;
}

/// The canvas x that column ``i`` of a destination drawn by ``f`` shows, within
/// a pixel or two: the composite and the source are rounded.
[[nodiscard]] double canvas_x(const ViewFit& f, const CanvasRegion& region, int i)
{
    const double from = region.left * f.canvas_width;
    const double across = (region.right - region.left) * f.canvas_width;
    return from + (i + 0.5 - f.target.x) * across / f.target.width;
}

/// A projector's soft edge's light at canvas x ``x``, between the columns
/// either side of it.
[[nodiscard]] double light_at(const ViewFit& f, const CanvasRegion& region,
                              const std::vector<float>& columns, double x, double gamma)
{
    for (int i = f.target.x; i + 1 < f.target.x + f.target.width; ++i) {
        const double a = canvas_x(f, region, i);
        const double b = canvas_x(f, region, i + 1);
        if (a <= x && x <= b) {
            const double t = (x - a) / (b - a);
            const double la = std::pow(columns[static_cast<std::size_t>(i)], gamma);
            const double lb = std::pow(columns[static_cast<std::size_t>(i + 1)], gamma);
            return la + (lb - la) * t;
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

/// A stored destination record on "out-main", with ``extra``.
[[nodiscard]] nlohmann::json record(const char* id, nlohmann::json extra = nlohmann::json::object())
{
    extra["id"] = id;
    extra["output"] = "out-main";
    extra["type"] = "ndi";
    return extra;
}

[[nodiscard]] OutputView view_read_from(const nlohmann::json& extra)
{
    DestinationRegistry registry;
    registry.replace(nlohmann::json::array({record("d", extra)}));
    REQUIRE(registry.all().size() == 1);
    return registry.all().front().view();
}

}  // namespace

TEST_CASE("A region's size in canvas pixels", "[render][destinations]")
{
    CHECK(region_pixels(1920, 1080, {}) == PixelRect{0, 0, 1920, 1080});
    CHECK(region_pixels(1920, 1080, {0.5, 0.5, 1.0, 1.0}) == PixelRect{960, 540, 960, 540});
    // Thirds of 1000: each edge rounded on its own, so they add up.
    const PixelRect a = region_pixels(1000, 100, {0.0, 0.0, 1.0 / 3, 1.0});
    const PixelRect b = region_pixels(1000, 100, {1.0 / 3, 0.0, 2.0 / 3, 1.0});
    const PixelRect c = region_pixels(1000, 100, {2.0 / 3, 0.0, 1.0, 1.0});
    CHECK(a.x + a.width == b.x);
    CHECK(b.x + b.width == c.x);
    CHECK(c.x + c.width == 1000);
    // Never empty; an invalid region, and a canvas of no size, are whole.
    CHECK(region_pixels(100, 100, {0.5, 0.5, 0.5003, 0.5003}) == PixelRect{50, 50, 1, 1});
    CHECK(region_pixels(1920, 1080, {0.5, 0.0, 0.25, 1.0}) == PixelRect{0, 0, 1920, 1080});
    CHECK(region_pixels(0, -5, {}) == PixelRect{0, 0, 1, 1});
}

TEST_CASE("A region is copied from the composite, its own size", "[render][destinations]")
{
    // Uncapped, the source is the target's size whatever the layout: never a
    // frame resampled by a pixel or two.
    const int canvases[][2] = {{1920, 1080}, {5120, 1080}, {1280, 1024}, {3840, 2160}};
    const int dests[][2] = {{1920, 1080}, {1000, 562}, {700, 394},
                            {274, 1080},  {1706, 1080}, {960, 540}};
    for (const auto& canvas : canvases) {
        for (const auto& dest : dests) {
            for (int n = 1; n <= 7; ++n) {
                for (int m = 1; m <= 3; ++m) {
                    for (int i = 0; i < n; ++i) {
                        for (int j = 0; j < m; ++j) {
                            const ViewFit f =
                                fit_view(canvas[0], canvas[1], cell(i, n, j, m), dest[0], dest[1]);
                            CAPTURE(canvas[0], canvas[1], dest[0], dest[1], n, m, i, j);
                            REQUIRE(area(f) <= k_cap);
                            REQUIRE(inside(f.target, dest[0], dest[1]));
                            REQUIRE(inside(f.source, f.composite_width, f.composite_height));
                            if (area(f) < 0.99 * k_cap) {
                                REQUIRE(f.source.width == f.target.width);
                                REQUIRE(f.source.height == f.target.height);
                            }
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("An LED wall's quadrants share one composite and tile it", "[render][destinations]")
{
    const ViewFit tl = fit_view(1920, 1080, cell(0, 2, 0, 2), 960, 540);
    const ViewFit br = fit_view(1920, 1080, cell(1, 2, 1, 2), 960, 540);
    CHECK(tl.composite_width == 1920);
    CHECK(tl.composite_height == 1080);
    CHECK(tl.source == PixelRect{0, 0, 960, 540});
    CHECK(br.source == PixelRect{960, 540, 960, 540});
    CHECK(tl.target == PixelRect{0, 0, 960, 540});
    CHECK(br.composite_width == tl.composite_width);

    // A quadrant on a destination twice its size: the whole output at twice
    // its size, so the quadrant is drawn sharp rather than scaled up.
    const ViewFit up = fit_view(1920, 1080, cell(0, 2, 0, 2), 1920, 1080);
    CHECK(up.composite_width == 3840);
    CHECK(up.composite_height == 2160);
    CHECK(up.source == PixelRect{0, 0, 1920, 1080});
}

TEST_CASE("Neighbouring tiles meet exactly at a whole scale, and overlap by a pixel or two off it",
          "[render][destinations]")
{
    struct Wall {
        int canvas_w, canvas_h, n, m, dest_w, dest_h;
        int most_off;
    };
    const Wall walls[] = {
        {1920, 1080, 2, 2, 960, 540, 0},
        {5760, 1080, 3, 1, 1920, 1080, 0},
        // 1706.67 canvas pixels a tile, on 1706 (even) wide: still exact.
        {5120, 1080, 3, 1, 1706, 1080, 0},
        {1920, 1080, 4, 4, 480, 270, 0},
        {1920, 1080, 7, 1, 274, 1080, 0},
        // A canvas a pixel short of its tiles: they keep a pixel's bar
        // rather than cut each other's picture.
        {5760, 1079, 3, 1, 1920, 1080, 0},
        // Tiles filling destinations a pixel or two off their shape.
        {5120, 1080, 3, 1, 1708, 1080, 2},
        {1920, 1080, 3, 1, 640, 1078, 2},
        {1920, 1080, 3, 3, 1000, 562, 2},
        {1920, 1080, 3, 3, 700, 394, 1},
    };
    for (const Wall& w : walls) {
        CAPTURE(w.canvas_w, w.canvas_h, w.n, w.m, w.dest_w, w.dest_h);
        std::vector<ViewFit> fits;
        for (int j = 0; j < w.m; ++j) {
            for (int i = 0; i < w.n; ++i) {
                fits.push_back(fit_view(w.canvas_w, w.canvas_h, cell(i, w.n, j, w.m), w.dest_w,
                                        w.dest_h));
            }
        }
        const auto at = [&](int i, int j) -> const ViewFit& {
            return fits[static_cast<std::size_t>(j * w.n + i)];
        };
        for (const ViewFit& f : fits) {
            REQUIRE(f.composite_width == at(0, 0).composite_width);
            REQUIRE(f.composite_height == at(0, 0).composite_height);
            REQUIRE(f.source.width == f.target.width);
            REQUIRE(f.source.height == f.target.height);
            REQUIRE(f.target.height >= w.dest_h - 1);
        }
        for (int j = 0; j < w.m; ++j) {
            for (int i = 0; i + 1 < w.n; ++i) {
                const int seam = at(i + 1, j).source.x - (at(i, j).source.x + at(i, j).source.width);
                CHECK(std::abs(seam) <= w.most_off);
            }
        }
        for (int j = 0; j + 1 < w.m; ++j) {
            for (int i = 0; i < w.n; ++i) {
                const int seam =
                    at(i, j + 1).source.y - (at(i, j).source.y + at(i, j).source.height);
                CHECK(std::abs(seam) <= w.most_off);
            }
        }
    }
}

TEST_CASE("A region of another shape is letterboxed, unless by a pixel",
          "[render][destinations]")
{
    // A square on 16:9 is pillarboxed in the middle.
    const ViewFit square = fit_view(1920, 1080, {.right = 0.28125, .bottom = 0.5}, 1920, 1080);
    CHECK(square.target == PixelRect{420, 0, 1080, 1080});
    CHECK(square.source == PixelRect{0, 0, 1080, 1080});

    // A pixel off on one axis (as rounding to even sides leaves it) fills
    // the destination, copied, with no bar.
    const ViewFit off = fit_view(1707, 540, {}, 1706, 540);
    CHECK(off.target == PixelRect{0, 0, 1706, 540});
    CHECK(off.source.width == 1706);
    CHECK(off.source.height == 540);
    // A whole canvas off on both has nothing beside it to fill with: it keeps
    // a pixel's bar each side, as the whole output drawn there does.
    const ViewFit both = fit_view(1707, 541, {}, 1706, 540);
    CHECK(both.target == PixelRect{1, 0, 1704, 540});
    CHECK(both.source == PixelRect{0, 0, 1704, 540});

    // All of a 16:9 canvas on a 16:10 screen: the target is where the canvas
    // is, between the bars.
    const ViewFit tall = fit_view(1920, 1080, {}, 1920, 1200);
    CHECK(tall.target == PixelRect{0, 60, 1920, 1080});
    CHECK(tall.source == PixelRect{0, 0, 1920, 1080});
}

TEST_CASE("A small region on a large destination is composited no larger than 4K UHD",
          "[render][destinations]")
{
    struct Case {
        int canvas_w, canvas_h;
        CanvasRegion region;
    };
    const Case cases[] = {
        {5120, 1080, {.left = 0.45, .top = 0.4, .right = 0.55, .bottom = 0.5}},
        {1280, 1024, {.left = 0.5, .top = 0.25, .right = 0.75, .bottom = 0.5}},
        // An 8K canvas's quadrant on a 4K screen: drawn at the cap, scaled up.
        {7680, 4320, {.left = 0.5, .top = 0.5}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.canvas_w, c.canvas_h);
        const ViewFit f = fit_view(c.canvas_w, c.canvas_h, c.region, 3840, 2160);
        CHECK(area(f) <= k_cap);
        CHECK(area(f) > 0.99 * k_cap);
        CHECK(f.source.width < f.target.width);
        CHECK(f.source.height < f.target.height);
        // The region's part of the composite, within the pixel and a half
        // that rounding the composite and each edge leaves.
        const double w = f.composite_width;
        const double h = f.composite_height;
        CHECK(std::abs(f.source.x - c.region.left * w) <= 1.5);
        CHECK(std::abs(f.source.x + f.source.width - c.region.right * w) <= 1.5);
        CHECK(std::abs(f.source.y - c.region.top * h) <= 1.5);
        CHECK(std::abs(f.source.y + f.source.height - c.region.bottom * h) <= 1.5);
    }
}

TEST_CASE("A region is the same part of the canvas at any size, and of any destination",
          "[render][destinations]")
{
    const CanvasRegion right_half{.left = 0.5};
    const ViewFit hd = fit_view(1920, 1080, right_half, 960, 1080);
    const ViewFit uhd = fit_view(3840, 2160, right_half, 960, 1080);
    CHECK(hd.source == PixelRect{960, 0, 960, 1080});
    CHECK(uhd.source == hd.source);  // the same composite: the canvas at half

    // Nonsense in is something drawable out.
    const ViewFit none = fit_view(0, -5, {.left = 0.7, .right = 0.2}, 0, 0);
    CHECK(none.composite_width >= 1);
    CHECK(none.composite_height >= 1);
    CHECK(inside(none.source, none.composite_width, none.composite_height));
    CHECK(inside(none.target, none.dest_width, none.dest_height));
}

TEST_CASE("A region is valid inside the canvas, in order, and at least a pixel across",
          "[render][destinations]")
{
    CHECK(CanvasRegion{}.valid());
    CHECK(CanvasRegion{}.whole());
    CHECK(CanvasRegion{.left = 0.25, .top = 0.5, .right = 0.75}.valid());
    CHECK_FALSE(CanvasRegion{.left = 0.5, .right = 0.5}.valid());
    CHECK_FALSE(CanvasRegion{.left = 0.6, .right = 0.4}.valid());
    CHECK_FALSE(CanvasRegion{.left = -0.1}.valid());
    CHECK_FALSE(CanvasRegion{.bottom = 1.5}.valid());
    CHECK_FALSE(CanvasRegion{.right = std::numeric_limits<double>::quiet_NaN()}.valid());
    CHECK_FALSE(CanvasRegion{.left = 0.5, .right = 0.5 + 1e-6}.valid());
    CHECK(CanvasRegion{.left = 0.5, .right = 0.5 + 1.0 / 7680}.valid());
}

TEST_CASE("A soft edge fades to nothing at its edge and is whole past its width",
          "[render][destinations]")
{
    const CanvasRegion left_part{.right = 0.375};
    const ViewFit f = fit_view(5120, 1080, left_part, 1920, 1080);
    CHECK(blend_factors({.region = left_part}, f).columns.empty());

    const OutputView view{.region = left_part, .blend = {.right = 0.0625}};
    const BlendFactors b = blend_factors(view, f);
    REQUIRE(b.columns.size() == 1920);
    REQUIRE(b.rows.size() == 1080);
    CHECK(std::all_of(b.rows.begin(), b.rows.end(), [](float v) { return v == 1.0f; }));
    // Columns 0 to 1599 are whole; 1600 to 1919 fade, to almost nothing.
    CHECK(b.columns[0] == 1.0f);
    CHECK(b.columns[1599] == 1.0f);
    CHECK(b.columns[1600] < 1.0f);
    CHECK(b.columns[1919] < 0.05f);
    CHECK(std::is_sorted(b.columns.begin() + 1600, b.columns.end(), std::greater<>()));

    // On a destination of another shape the bars are not faded: the soft
    // edge is at the canvas's edge.
    const OutputView whole_blended{.blend = {.left = 0.1}};
    const ViewFit tall = fit_view(1920, 1080, {}, 1920, 1200);
    const BlendFactors t = blend_factors(whole_blended, tall);
    CHECK(t.rows[0] == 1.0f);       // a bar
    CHECK(t.rows[1199] == 1.0f);    // a bar
    CHECK(t.columns[0] < 0.05f);    // the canvas's left edge
}

TEST_CASE("Overlapping projectors light their overlap as brightly as the rest",
          "[render][destinations]")
{
    // Three projectors on 5120 x 1080, each 1920 of it, overlapping by 320.
    const double w = 320.0 / 5120.0;
    const OutputView a{.region = {.right = 1920.0 / 5120}, .blend = {.right = w}};
    const OutputView b{.region = {.left = 1600.0 / 5120, .right = 3520.0 / 5120},
                       .blend = {.left = w, .right = w}};

    for (const double gamma : {1.0, 1.8, 2.2, 2.6}) {
        CAPTURE(gamma);
        OutputView ga = a;
        OutputView gb = b;
        ga.blend.gamma = gamma;
        gb.blend.gamma = gamma;

        // At 1:1 the projectors' pixels fall on the same canvas pixels.
        const ViewFit fa = fit_view(5120, 1080, a.region, 1920, 1080);
        const ViewFit fb = fit_view(5120, 1080, b.region, 1920, 1080);
        const auto ca = blend_factors(ga, fa).columns;
        const auto cb = blend_factors(gb, fb).columns;
        for (int x = 1600; x < 1920; ++x) {
            const double light = std::pow(ca[static_cast<std::size_t>(x)], gamma)
                                 + std::pow(cb[static_cast<std::size_t>(x - 1600)], gamma);
            REQUIRE(std::abs(light - 1.0) < 1e-5);
        }

        // Smaller projectors (a scale that is not whole), and two of
        // different sizes side by side: compared at the same place in the
        // picture.
        for (const auto& sizes : {std::pair{1366, 1366}, std::pair{1920, 1366}}) {
            CAPTURE(sizes.first, sizes.second);
            const ViewFit pa =
                fit_view(5120, 1080, a.region, sizes.first, sizes.first == 1920 ? 1080 : 768);
            const ViewFit pb =
                fit_view(5120, 1080, b.region, sizes.second, sizes.second == 1920 ? 1080 : 768);
            const auto la = blend_factors(ga, pa).columns;
            const auto lb = blend_factors(gb, pb).columns;
            // Where each pixel shows is known only to within the pixel or
            // two that rounding moves it, a few thousandths of the fade.
            for (int i = pa.target.x; i < pa.target.x + pa.target.width; ++i) {
                const double x = canvas_x(pa, a.region, i);
                if (x < 1602.0 || x > 1918.0) {
                    continue;
                }
                const double light = std::pow(la[static_cast<std::size_t>(i)], gamma)
                                     + light_at(pb, b.region, lb, x, gamma);
                REQUIRE(std::abs(light - 1.0) < 0.02);
            }
        }
    }

    // Four in a square, overlapping 320 both ways: where all four overlap,
    // their light adds up to one too.
    const double wx = 320.0 / 3520.0;
    const double wy = 320.0 / 1840.0;
    const double split_x = 1600.0 / 3520.0;
    const double end_x = 1920.0 / 3520.0;
    const double split_y = 760.0 / 1840.0;
    const double end_y = 1080.0 / 1840.0;
    const OutputView quads[] = {
        {.region = {.right = end_x, .bottom = end_y}, .blend = {.right = wx, .bottom = wy}},
        {.region = {.left = split_x, .bottom = end_y}, .blend = {.left = wx, .bottom = wy}},
        {.region = {.top = split_y, .right = end_x}, .blend = {.right = wx, .top = wy}},
        {.region = {.left = split_x, .top = split_y}, .blend = {.left = wx, .top = wy}},
    };
    std::vector<BlendFactors> factors;
    for (const OutputView& q : quads) {
        factors.push_back(blend_factors(q, fit_view(3520, 1840, q.region, 1920, 1080)));
    }
    for (int x = 1600; x < 1920; x += 7) {
        for (int y = 760; y < 1080; y += 7) {
            double light = 0.0;
            for (std::size_t q = 0; q < 4; ++q) {
                const int col = x - (q % 2 == 0 ? 0 : 1600);
                const int row = y - (q < 2 ? 0 : 760);
                light += std::pow(factors[q].columns[static_cast<std::size_t>(col)]
                                      * factors[q].rows[static_cast<std::size_t>(row)],
                                  2.2);
            }
            REQUIRE(std::abs(light - 1.0) < 1e-5);
        }
    }
}

TEST_CASE("A soft edge is valid within its region, with a sensible gamma",
          "[render][destinations]")
{
    const CanvasRegion half{.right = 0.5};
    CHECK(EdgeBlend{}.none());
    CHECK(EdgeBlend{.left = 0.25, .right = 0.25}.valid_for(half));
    // Pixel widths kept as fractions may come out a rounding error over.
    CHECK(EdgeBlend{.left = 0.1, .right = 0.4 + 1e-12}.valid_for(half));
    CHECK_FALSE(EdgeBlend{.left = 0.3, .right = 0.3}.valid_for(half));
    CHECK_FALSE(EdgeBlend{.top = -0.1}.valid_for(half));
    CHECK_FALSE(EdgeBlend{.left = 0.1, .gamma = 0.5}.valid_for(half));
    CHECK_FALSE(EdgeBlend{.left = 0.1, .gamma = std::numeric_limits<double>::quiet_NaN()}
                    .valid_for(half));
    // One not valid draws no soft edge at all.
    CHECK(blend_factors({.region = half, .blend = {.left = 0.3, .right = 0.3}},
                        fit_view(1920, 1080, half, 960, 1080))
              .columns.empty());
}

TEST_CASE("A destination's record keeps the part it shows and its soft edges",
          "[render][destinations]")
{
    DestinationRegistry registry;
    registry.replace(nlohmann::json::array({record("plain"), record("tile")}));
    REQUIRE(registry.all().size() == 2);
    const OutputView tile{.region = {.left = 1600.0 / 5120, .right = 3520.0 / 5120},
                          .blend = {.left = 0.0625, .right = 0.0625, .gamma = 2.4}};
    registry.find(QStringLiteral("tile"))->part = {.shown = PartShown::Custom, .custom = tile};

    const nlohmann::json records = registry.records();
    // One showing all of its output has neither in its record.
    CHECK_FALSE(records[0].contains("region"));
    CHECK_FALSE(records[0].contains("blend"));
    CHECK(records[1].contains("region"));
    CHECK(records[1].contains("blend"));

    DestinationRegistry again;
    again.replace(records);
    CHECK(again.find(QStringLiteral("plain"))->part.view() == OutputView{});
    CHECK(again.find(QStringLiteral("tile"))->part.view() == tile);
}

TEST_CASE("A stored part or soft edge that cannot be is read as none",
          "[render][destinations]")
{
    // An edge not given is where all of the canvas has it.
    CHECK(view_read_from({{"region", {{"right", 0.5}}}}).region
          == CanvasRegion{.right = 0.5});
    CHECK(view_read_from({{"blend", {{"left", 0.1}}}}).blend == EdgeBlend{.left = 0.1});

    const nlohmann::json bad[] = {
        {{"region", {{"left", 0.8}, {"right", 0.2}}}},
        {{"region", {{"left", -0.5}}}},
        {{"region", {{"bottom", 2}}}},
        {{"region", {{"top", "half"}}}},
        {{"region", {{"left", "0.5"}, {"right", 0.75}}}},
        {{"region", "0,0,960,540"}},
        {{"region", {{"left", 1e300}}}},
    };
    for (const auto& extra : bad) {
        CAPTURE(extra.dump());
        CHECK(view_read_from(extra).region.whole());
    }

    const nlohmann::json bad_blends[] = {
        {{"blend", {{"left", -0.1}}}},
        {{"blend", {{"left", 0.3}, {"right", 0.3}}}, {"region", {{"right", 0.5}}}},
        {{"blend", {{"left", 0.1}, {"gamma", 9}}}},
        {{"blend", {{"left", 0.1}, {"gamma", 0}}}},
        {{"blend", {{"top", 0.7}, {"bottom", 0.7}}}},
        // Kept with a part that cannot be: a whole output with a soft edge
        // nobody chose for it, so it goes too.
        {{"blend", {{"left", 0.1}}}, {"region", {{"left", 0.8}, {"right", 0.2}}}},
        {{"blend", {{"left", 0.1}}}, {"region", "0,0,960,540"}},
        {{"blend", {{"left", 0.1}}}, {"region", {{"right", nullptr}}}},
    };
    for (const auto& extra : bad_blends) {
        CAPTURE(extra.dump());
        CHECK(view_read_from(extra).blend == EdgeBlend{});
    }

    // A soft edge exactly as wide as its region is kept.
    CHECK(view_read_from({{"region", {{"right", 0.5}}}, {"blend", {{"left", 0.25}, {"right", 0.25}}}})
              .blend
          == EdgeBlend{.left = 0.25, .right = 0.25});
}

TEST_CASE("A destination's record keeps its rotation, one of the quarters", "[render][destinations][rotation]")
{
    DestinationRegistry registry;
    registry.replace(nlohmann::json::array({record("plain"), record("side")}));
    registry.find(QStringLiteral("side"))->rotation = 270;
    const nlohmann::json records = registry.records();
    CHECK_FALSE(records[0].contains("rotation"));
    CHECK(records[1].value("rotation", 0) == 270);

    CHECK(view_read_from({{"rotation", 90}}).rotation == 90);
    CHECK(view_read_from({{"rotation", 45}}).rotation == 0);
    CHECK(view_read_from({{"rotation", "90"}}).rotation == 0);
    // Whatever becomes of its part.
    CHECK(view_read_from({{"rotation", 90}, {"region", "0,0,960,540"}}).rotation == 90);

    // Drawn with a part that cannot be, the whole output is still turned.
    const OutputView odd{.region = {.left = 0.8, .right = 0.2}, .rotation = 90};
    CHECK(seventhslide::render::as_drawn(odd) == OutputView{.rotation = 90});
    CHECK_FALSE(OutputView{.rotation = 180}.whole());
}
