#include <seventhslide/render/output_part.hpp>

#include <seventhslide/util/enum_names.hpp>

#include <algorithm>

namespace seventhslide::render {
namespace {

constexpr util::Named<PartShown> k_shown[] = {
    {PartShown::All, "all"},
    {PartShown::Grid, "grid"},
    {PartShown::Custom, "custom"},
};

/// ``overlap`` within what ``side`` squares can have; none for NaN.
[[nodiscard]] double overlap_of(double overlap, int side) noexcept
{
    return overlap > 0.0 ? std::min(overlap, GridPart::max_overlap(side)) : 0.0;
}

/// Where square ``i`` of ``side`` starts along its axis.
[[nodiscard]] double start_of(int i, int side, double overlap) noexcept
{
    return i * (1.0 - overlap) / side;
}

/// Where it ends: the last at exactly 1, which rounding could miss.
[[nodiscard]] double end_of(int i, int side, double overlap) noexcept
{
    return i + 1 == side ? 1.0 : start_of(i + 1, side, overlap) + overlap;
}

}  // namespace

std::string_view part_shown_name(PartShown shown) noexcept
{
    return util::name_of(k_shown, shown);
}

std::optional<PartShown> part_shown_from_name(std::string_view name) noexcept
{
    return util::find_value(k_shown, name);
}

GridPart GridPart::normalized() const noexcept
{
    GridPart g = *this;
    g.columns = std::clamp(columns, 1, k_max_side);
    g.rows = std::clamp(rows, 1, k_max_side);
    g.column = std::clamp(column, 0, g.columns - 1);
    g.row = std::clamp(row, 0, g.rows - 1);
    g.overlap_x = overlap_of(overlap_x, g.columns);
    g.overlap_y = overlap_of(overlap_y, g.rows);
    return g;
}

OutputView GridPart::view() const noexcept
{
    const GridPart g = normalized();
    OutputView out;
    out.region = {.left = start_of(g.column, g.columns, g.overlap_x),
                  .top = start_of(g.row, g.rows, g.overlap_y),
                  .right = end_of(g.column, g.columns, g.overlap_x),
                  .bottom = end_of(g.row, g.rows, g.overlap_y)};
    if (g.soft_edges) {
        // Only where there is a neighbour to overlap.
        out.blend.left = g.column > 0 ? g.overlap_x : 0.0;
        out.blend.right = g.column + 1 < g.columns ? g.overlap_x : 0.0;
        out.blend.top = g.row > 0 ? g.overlap_y : 0.0;
        out.blend.bottom = g.row + 1 < g.rows ? g.overlap_y : 0.0;
    }
    return out;
}

OutputPart OutputPart::normalized() const noexcept
{
    return {.shown = shown,
            .grid = grid.normalized(),
            .custom = shown == PartShown::Custom ? as_drawn(custom) : OutputView{}};
}

OutputView OutputPart::view() const noexcept
{
    switch (shown) {
    case PartShown::All:
        break;
    case PartShown::Grid:
        return grid.view();
    case PartShown::Custom:
        return custom;
    }
    return {};
}

}  // namespace seventhslide::render
