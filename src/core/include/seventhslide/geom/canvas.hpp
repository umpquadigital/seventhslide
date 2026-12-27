#pragma once

// Canvas sizes and the mapping between them. A layout is in the pixels of one
// canvas, which it records; CanvasMapping carries it onto another.

#include <algorithm>
#include <cmath>

namespace seventhslide::geom {

struct CanvasSize {
    int width = 1920;
    int height = 1080;

    [[nodiscard]] constexpr bool valid() const noexcept { return width > 0 && height > 0; }
    [[nodiscard]] bool operator==(const CanvasSize&) const noexcept = default;
};

/// The canvas stock designs are authored on.
inline constexpr CanvasSize k_reference_canvas{1920, 1080};

/// Largest canvas an output may declare (8K UHD).
inline constexpr CanvasSize k_max_canvas{7680, 4320};

/// True when an output may declare ``canvas``: both sides positive and
/// within ``k_max_canvas`` (``canvas_size_problem`` says why not).
[[nodiscard]] constexpr bool within_limits(CanvasSize canvas) noexcept
{
    return canvas.valid() && canvas.width <= k_max_canvas.width
           && canvas.height <= k_max_canvas.height;
}

/// ``canvas`` when an output may declare it (``within_limits``), else the
/// reference canvas: a stored or synced canvas no editor makes is read so.
[[nodiscard]] constexpr CanvasSize canvas_or_reference(CanvasSize canvas) noexcept
{
    return within_limits(canvas) ? canvas : k_reference_canvas;
}

/// ``canvas_or_reference`` of ``{width, height}``.
[[nodiscard]] constexpr CanvasSize canvas_or_reference(int width, int height) noexcept
{
    return canvas_or_reference(CanvasSize{width, height});
}

/// True when the two canvases have exactly the same aspect ratio.
[[nodiscard]] constexpr bool same_aspect(CanvasSize a, CanvasSize b) noexcept
{
    return a.valid() && b.valid()
        && static_cast<long long>(a.width) * b.height == static_cast<long long>(b.width) * a.height;
}

/// How a layout authored on one canvas lands on another.
class CanvasMapping {
public:
    /// Positions and extents per axis; type by the smaller axis factor, so
    /// text never outgrows its box. The mapping a layout gets when it paints on
    /// another output.
    [[nodiscard]] static CanvasMapping stretch(CanvasSize from, CanvasSize to) noexcept
    {
        const auto [sx, sy] = factors(from, to);
        return CanvasMapping(sx, sy, std::min(sx, sy));
    }

    /// Positions and extents per axis; type by the geometric mean of the two
    /// factors. The mapping a layout gets, once, when its output changes
    /// canvas: the same uniform scale as ``stretch`` while the shape holds, and
    /// one whose reverse undoes it exactly when the shape changes.
    [[nodiscard]] static CanvasMapping resize(CanvasSize from, CanvasSize to) noexcept
    {
        const auto [sx, sy] = factors(from, to);
        return CanvasMapping(sx, sy, std::sqrt(sx * sy));
    }

    [[nodiscard]] constexpr bool is_identity() const noexcept
    {
        return sx_ == 1.0 && sy_ == 1.0 && type_ == 1.0;
    }

    [[nodiscard]] constexpr double x(double v) const noexcept { return v * sx_; }
    [[nodiscard]] constexpr double y(double v) const noexcept { return v * sy_; }
    [[nodiscard]] constexpr double width(double v) const noexcept { return v * sx_; }
    [[nodiscard]] constexpr double height(double v) const noexcept { return v * sy_; }

    /// A typographic or stroke length (letter spacing, border width).
    [[nodiscard]] constexpr double length(double v) const noexcept { return v * type_; }

    /// A whole-pixel typographic length (line gap, verse gap). Stays at least 1
    /// when the source was positive, so a gap never silently disappears.
    [[nodiscard]] int pixels(int v) const noexcept
    {
        if (v <= 0) {
            return v;
        }
        return std::max(1, static_cast<int>(std::lround(v * type_)));
    }

    /// A font size in pixels; ``0`` ("same as the box") is kept.
    [[nodiscard]] int font_size(int v) const noexcept { return pixels(v); }

private:
    constexpr CanvasMapping(double sx, double sy, double type) noexcept
        : sx_(sx), sy_(sy), type_(type)
    {
    }

    struct Factors {
        double sx;
        double sy;
    };

    [[nodiscard]] static Factors factors(CanvasSize from, CanvasSize to) noexcept
    {
        const CanvasSize f = from.valid() ? from : k_reference_canvas;
        const CanvasSize t = to.valid() ? to : f;
        return {static_cast<double>(t.width) / f.width, static_cast<double>(t.height) / f.height};
    }

    double sx_;
    double sy_;
    double type_;
};

}  // namespace seventhslide::geom
