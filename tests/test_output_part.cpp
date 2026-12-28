// Which part of its output a destination shows, as it is picked: a square of
// a grid of any size, with and without an overlap, or a part placed by hand.
// How it is kept in a destination's record, changed by its row's names, and
// how it fits a screen of another shape.

#include <catch2/catch_test_macros.hpp>

#include "destination_rows.hpp"

#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/destination_registry.hpp>
#include <seventhslide/render/output_part.hpp>

#include <nlohmann/json.hpp>

#include <QSize>
#include <QString>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <limits>

using seventhslide::app::output_part_from;
using seventhslide::app::output_part_row;
using seventhslide::app::part_fit_row;
using seventhslide::render::CanvasRegion;
using seventhslide::render::Destination;
using seventhslide::render::DestinationRegistry;
using seventhslide::render::EdgeBlend;
using seventhslide::render::GridPart;
using seventhslide::render::OutputPart;
using seventhslide::render::OutputView;
using seventhslide::render::PartShown;
using seventhslide::render::region_pixels;

namespace {

[[nodiscard]] bool near(double a, double b)
{
    return std::abs(a - b) < 1e-12;
}

[[nodiscard]] OutputPart grid_of(const GridPart& grid)
{
    return {.shown = PartShown::Grid, .grid = grid};
}

[[nodiscard]] OutputPart changed(const OutputPart& base, const QVariantMap& changes)
{
    const auto part = output_part_from(changes, base);
    REQUIRE(part);
    return *part;
}

/// The one destination of a registry read from a record with ``extra``.
[[nodiscard]] OutputPart part_read_from(nlohmann::json extra)
{
    extra.update({{"id", "d"}, {"output", "out-main"}, {"type", "display"}});
    DestinationRegistry registry;
    registry.replace(nlohmann::json::array({extra}));
    REQUIRE(registry.all().size() == 1);
    return registry.all().front().part;
}

[[nodiscard]] nlohmann::json record_of(const OutputPart& part)
{
    DestinationRegistry registry;
    registry.replace(nlohmann::json::array({{{"id", "d"}, {"output", "out-main"}, {"type", "display"}}}));
    registry.all().front().part = part;
    return registry.records().at(0);
}

}  // namespace

TEST_CASE("A grid's squares cover the output, each overlapping its neighbours by as much",
          "[render][destinations]")
{
    for (int side = 1; side <= GridPart::k_max_side; ++side) {
        const double most = GridPart::max_overlap(side);
        for (const double overlap : {0.0, 6.0 / 1920, most / 2, most}) {
            CAPTURE(side, overlap);
            GridPart grid{.columns = side, .rows = 1, .overlap_x = overlap};
            grid = grid.normalized();
            const double lap = grid.overlap_x;
            OutputView before;
            for (grid.column = 0; grid.column < side; ++grid.column) {
                const OutputView at = grid.view();
                CAPTURE(grid.column);
                CHECK(at.region.valid());
                CHECK(at.blend.valid_for(at.region));
                CHECK(at.region.top == 0.0);
                CHECK(at.region.bottom == 1.0);
                const bool first = grid.column == 0;
                const bool last = grid.column == side - 1;
                CHECK(at.blend == EdgeBlend{.left = first ? 0.0 : lap, .right = last ? 0.0 : lap});
                if (first) {
                    CHECK(at.region.left == 0.0);
                } else {
                    CHECK(near(before.region.right - at.region.left, lap));
                    CHECK(near(at.region.right - at.region.left, before.region.right - before.region.left));
                }
                if (!first && lap == 0.0) {
                    CHECK(at.region.left == before.region.right);
                }
                if (last) {
                    CHECK(at.region.right == 1.0);
                }
                before = at;
            }
        }
    }
    CHECK(GridPart{.columns = 1, .rows = 1}.view().whole());
}

TEST_CASE("A grid's square is a column across and a row down", "[render][destinations]")
{
    // Two projectors by two, 320 by 120 pixels of 3520 x 2040 between them:
    // each a 1920 x 1080 picture.
    GridPart grid{.columns = 2, .rows = 2, .column = 1, .row = 0,
                  .overlap_x = 320.0 / 3520, .overlap_y = 120.0 / 2040};
    CHECK(region_pixels(3520, 2040, grid.view().region) == seventhslide::render::PixelRect{1600, 0, 1920, 1080});
    CHECK(grid.view().blend == EdgeBlend{.left = grid.overlap_x, .bottom = grid.overlap_y});
    grid.column = 0;
    grid.row = 1;
    CHECK(region_pixels(3520, 2040, grid.view().region) == seventhslide::render::PixelRect{0, 960, 1920, 1080});
    CHECK(grid.view().blend == EdgeBlend{.right = grid.overlap_x, .top = grid.overlap_y});
    grid.soft_edges = false;
    CHECK(grid.view().blend.none());
}

TEST_CASE("A grid out of range is brought into it", "[render][destinations]")
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(GridPart{.columns = 99, .rows = 0, .column = 50, .row = -3, .overlap_x = 5, .overlap_y = 0.2}
              .normalized()
          == GridPart{.columns = 16, .rows = 1, .column = 15, .row = 0, .overlap_x = 1.0 / 17, .overlap_y = 0});
    CHECK(GridPart{.overlap_x = nan, .overlap_y = -1}.normalized() == GridPart{});
}

TEST_CASE("A destination's record keeps how its part was picked, and what it comes to",
          "[render][destinations]")
{
    CHECK_FALSE(record_of({}).contains("shows"));
    CHECK_FALSE(record_of({}).contains("grid"));

    const GridPart grid{.columns = 5, .rows = 4, .column = 3, .row = 2, .overlap_x = 0.03, .soft_edges = false};
    const auto kept = record_of(grid_of(grid));
    CHECK(kept.value("shows", "") == "grid");
    CHECK(part_read_from(kept) == grid_of(grid));

    // A build that knows no grid draws the same, and what it saves is a part
    // placed by hand.
    auto older = kept;
    older.erase("shows");
    older.erase("grid");
    CHECK(part_read_from(older) == OutputPart{.shown = PartShown::Custom, .custom = grid.view()});

    // Another way picked, the grid is there for when it is again.
    const OutputPart put_by{.shown = PartShown::All, .grid = grid};
    CHECK(part_read_from(record_of(put_by)) == put_by);
    CHECK_FALSE(record_of(put_by).contains("region"));
    // By hand, all of the output is still by hand.
    const OutputPart whole{.shown = PartShown::Custom};
    CHECK(part_read_from(record_of(whole)) == whole);

    // What cannot be is brought into range, or as a new destination has it.
    CHECK(part_read_from({{"shows", "grid"}, {"grid", "2x2"}}) == grid_of({}));
    CHECK(part_read_from({{"shows", "grid"}, {"grid", {{"columns", 3}, {"column", 9}, {"rows", "x"}}}})
          == grid_of({.columns = 3, .column = 2}));
    CHECK(part_read_from({{"shows", "sideways"}}) == OutputPart{});
}

TEST_CASE("A destination's part is changed by its row's names, and brought into range", "[app][destinations]")
{
    // A grid, a square of it, then a smaller grid.
    OutputPart part = changed({}, {{QStringLiteral("shows"), QStringLiteral("grid")}});
    CHECK(part == grid_of({}));
    part = changed(part, {{QStringLiteral("columns"), 5}, {QStringLiteral("rows"), 5}});
    part = changed(part, {{QStringLiteral("column"), 3}, {QStringLiteral("row"), 2}});
    CHECK(part == grid_of({.columns = 5, .rows = 5, .column = 3, .row = 2}));
    CHECK(changed(part, {{QStringLiteral("columns"), 3}}).grid.column == 2);
    part = changed(part, {{QStringLiteral("overlapX"), 0.05}, {QStringLiteral("softEdges"), false}});
    CHECK(part.grid.overlap_x == 0.05);
    CHECK_FALSE(part.grid.soft_edges);
    CHECK(changed(part, {{QStringLiteral("overlapX"), 9}}).grid.overlap_x == GridPart::max_overlap(5));

    // The row says each by the same names.
    const QVariantMap row = output_part_row(part);
    CHECK(changed({}, row) == part);
    CHECK(near(row.value(QStringLiteral("cellWidth")).toDouble(), 0.24));

    // By hand starts as what was shown; all of the output has none of it, and
    // the grid comes back as it was.
    part.grid.soft_edges = true;
    OutputPart placed = changed(part, {{QStringLiteral("shows"), QStringLiteral("custom")}});
    CHECK(placed.view() == part.view());
    CHECK(changed(placed, {{QStringLiteral("shows"), QStringLiteral("all")}}).view().whole());
    CHECK(changed(placed, {{QStringLiteral("shows"), QStringLiteral("grid")}}) == part);

    // A part as wide as it is asked to be, moved to fit; then its soft edges
    // no wider than it.
    placed = changed({}, {{QStringLiteral("shows"), QStringLiteral("custom")}});
    // As wide as the output, it is cut where it is moved, but not away.
    CHECK(changed(placed, {{QStringLiteral("x"), 0.25}}).view().region == CanvasRegion{.left = 0.25});
    CHECK(changed(placed, {{QStringLiteral("x"), 1}}).view().region.whole());
    placed = changed(placed, {{QStringLiteral("width"), 0.25}, {QStringLiteral("x"), 0.5}});
    CHECK(placed.view().region == CanvasRegion{.left = 0.5, .right = 0.75});
    CHECK(changed(placed, {{QStringLiteral("x"), 2}}).view().region == CanvasRegion{.left = 0.75, .right = 1.0});
    CHECK(changed(placed, {{QStringLiteral("width"), 1}}).view().region.whole());
    CHECK(changed(placed, {{QStringLiteral("width"), 0}}).view().region.valid());
    const auto soft = changed(placed, {{QStringLiteral("softLeft"), 0.2}, {QStringLiteral("softRight"), 0.2}});
    CHECK(near(soft.view().blend.left, 0.2));
    CHECK(near(soft.view().blend.right, 0.05));
    // Given alone, one stops at the other.
    CHECK(near(changed(soft, {{QStringLiteral("softLeft"), 1}}).view().blend.left, 0.2));
    CHECK(near(changed(soft, {{QStringLiteral("softLeft"), 1}}).view().blend.right, 0.05));
    CHECK(near(changed(soft, {{QStringLiteral("softRight"), 1}}).view().blend.right, 0.05));

    const double inf = std::numeric_limits<double>::infinity();
    CHECK_FALSE(output_part_from({{QStringLiteral("shows"), QStringLiteral("half")}}, {}));
    CHECK_FALSE(output_part_from({{QStringLiteral("columns"), QStringLiteral("two")}}, {}));
    CHECK_FALSE(output_part_from({{QStringLiteral("x"), inf}}, placed));
    CHECK_FALSE(output_part_from({{QStringLiteral("softEdges"), QStringLiteral("yes")}}, {}));
}

TEST_CASE("A part of another shape than its screen says where its bars are, and what would fill it",
          "[app][destinations]")
{
    const QSize hd(1920, 1080);
    const auto fit_of = [](const OutputPart& part, QSize canvas, QSize screen, int rotation = 0) {
        Destination d;
        d.part = part;
        d.rotation = rotation;
        return part_fit_row(d, canvas, screen);
    };
    const auto bars = [&](const OutputPart& part, QSize canvas, QSize screen, int rotation = 0) {
        const QVariantMap fit = fit_of(part, canvas, screen, rotation);
        return fit.isEmpty() ? QString()
                             : QStringLiteral("%1 %2x%3")
                                   .arg(fit.value(QStringLiteral("atSides")).toBool() ? "sides" : "ends")
                                   .arg(fit.value(QStringLiteral("fillW")).toInt())
                                   .arg(fit.value(QStringLiteral("fillH")).toInt());
    };
    const OutputPart square = grid_of({});
    const OutputPart half = grid_of({.columns = 2, .rows = 1});
    CHECK(bars(square, hd, hd).isEmpty());
    CHECK(bars({}, QSize(1000, 1000), hd).isEmpty());
    CHECK(bars(half, hd, hd) == QStringLiteral("sides 3840x1080"));
    CHECK(bars(half, QSize(3840, 1080), hd).isEmpty());
    CHECK(bars(grid_of({.columns = 1, .rows = 2}), hd, hd) == QStringLiteral("ends 1920x2160"));
    // Turned, on a screen mounted on its side.
    CHECK(bars(half, hd.transposed(), hd, 90) == QStringLiteral("sides 2160x1920"));
    CHECK(bars(half, QSize(2160, 1920), hd, 270).isEmpty());
    CHECK(bars(half, QSize(3840, 1080), hd, 180).isEmpty());
    // No output is large enough, or what would fill it is not a grid's to say.
    CHECK(bars(grid_of({.columns = 5, .rows = 1}), hd, hd) == QStringLiteral("sides 0x0"));
    CHECK(bars({.shown = PartShown::Custom, .custom = half.view()}, hd, hd) == QStringLiteral("sides 0x0"));
    // Blended, the output that fills both keeps the share they overlap by.
    const OutputPart blended = grid_of({.columns = 2, .rows = 1, .overlap_x = 320.0 / 3520});
    CHECK(bars(blended, hd, hd) == QStringLiteral("sides 3520x1080"));
    // A size not known says nothing.
    CHECK(bars(half, QSize(0, 1080), hd).isEmpty());
    CHECK(bars(half, hd, QSize()).isEmpty());
    // Any grid on any screen fills it on the output it names.
    for (const QSize screen : {hd, QSize(512, 512), QSize(1280, 800), QSize(1080, 1920)}) {
        for (int side = 1; side <= GridPart::k_max_side; ++side) {
            const OutputPart part = grid_of({.columns = side, .rows = 2, .overlap_x = GridPart::max_overlap(side) / 3});
            const QVariantMap fit = fit_of(part, QSize(1000, 700), screen);
            const QSize fill(fit.value(QStringLiteral("fillW")).toInt(), fit.value(QStringLiteral("fillH")).toInt());
            CAPTURE(side, screen.width(), fill.width());
            CHECK((fill.isEmpty() || fit_of(part, fill, screen).isEmpty()));
        }
    }
}
