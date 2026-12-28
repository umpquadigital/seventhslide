#pragma once

// Which part of its output a destination shows, as the operator sets it: all
// of it, a square of a grid (an LED wall's tile, one of two projectors side by
// side), or a part placed by hand. ``OutputPart::view`` is what is drawn.

#include <seventhslide/render/output_view.hpp>

#include <optional>
#include <string_view>

namespace seventhslide::render {

/// One square of a grid that covers the canvas. Neighbours may overlap, for
/// projectors to blend.
struct GridPart {
    /// The most squares across, and down.
    static constexpr int k_max_side = 16;

    int columns = 2;
    int rows = 2;
    /// The square shown, from 0.
    int column = 0;
    int row = 0;
    /// What two neighbours share, as a fraction of the canvas's width and of
    /// its height: the same part of a square whatever size the canvas is.
    double overlap_x = 0.0;
    double overlap_y = 0.0;
    /// Fade out across each overlap.
    bool soft_edges = true;

    /// The widest overlap of ``side`` squares: the soft edges at a square's
    /// two sides just meet.
    [[nodiscard]] static constexpr double max_overlap(int side) noexcept
    {
        return side > 1 ? 1.0 / (side + 1) : 0.0;
    }
    /// In range: a grid no larger than ``k_max_side``, a square of it, and
    /// overlaps no wider than ``max_overlap``.
    [[nodiscard]] GridPart normalized() const noexcept;
    /// The square. Squares with no overlap share their edge exactly.
    [[nodiscard]] OutputView view() const noexcept;
    [[nodiscard]] bool operator==(const GridPart&) const noexcept = default;
};

/// How a destination's part is chosen.
enum class PartShown { All, Grid, Custom };
/// Its name in stored records and in QML: "all", "grid", "custom".
[[nodiscard]] std::string_view part_shown_name(PartShown shown) noexcept;
[[nodiscard]] std::optional<PartShown> part_shown_from_name(std::string_view name) noexcept;

struct OutputPart {
    PartShown shown = PartShown::All;
    /// Kept while another way is picked, for when this one is again.
    GridPart grid;
    /// The part placed by hand; all of the canvas unless ``Custom`` is picked.
    OutputView custom;

    /// ``grid`` normalized, and ``custom`` as it is drawn (``as_drawn``).
    [[nodiscard]] OutputPart normalized() const noexcept;
    [[nodiscard]] OutputView view() const noexcept;
    [[nodiscard]] bool operator==(const OutputPart&) const noexcept = default;
};

}  // namespace seventhslide::render
