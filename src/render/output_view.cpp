#include <seventhslide/render/output_view.hpp>

#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/render/canvas_fit.hpp>
#include <seventhslide/util/numbers.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace seventhslide::render {
namespace {

/// The largest composite a region is drawn from, in pixels: 4K UHD's. A
/// larger one would not composite within a frame's time, and while a
/// transition runs the compositor keeps several pictures its size.
constexpr double k_max_composite_pixels = 3840.0 * 2160.0;

/// The gammas a soft edge may correct for.
constexpr double k_min_blend_gamma = 1.0;
constexpr double k_max_blend_gamma = 3.0;

/// Room for sizes given in pixels and kept as fractions, which may come out a
/// rounding error over or under what they were.
constexpr double k_fraction_slack = 1e-9;

/// ``v``, a whole number already, as an int; ``fallback`` when no int holds it.
[[nodiscard]] int to_int(double v, int fallback) noexcept
{
    return util::int_from(v).value_or(fallback);
}

[[nodiscard]] int rounded(double v, int fallback) noexcept
{
    return to_int(std::round(v), fallback);
}

[[nodiscard]] bool in_unit(double v) noexcept
{
    return v >= 0.0 && v <= 1.0;  // false for NaN
}

/// Where one axis of a region lies in the composite.
struct Span {
    int from = 0;
    int length = 1;
};

/// One axis of a region's place in the composite: from ``from`` to ``to``
/// (canvas pixels) at ``scale`` after ``offset``, each edge rounded on its
/// own, kept within ``limit`` and at least a pixel. Then, unless ``capped``,
/// exactly ``want`` pixels: both edges moved out (or in) by half the
/// difference, so a tile filling a destination a pixel or two off its shape
/// takes those pixels from both its neighbours alike; and moved along
/// together where that would leave the composite.
[[nodiscard]] Span place(double from, double to, double offset, double scale, int limit,
                         int want, bool capped) noexcept
{
    int a = std::clamp(rounded(offset + from * scale, 0), 0, limit);
    int b = std::clamp(rounded(offset + to * scale, limit), 0, limit);
    if (!capped) {
        want = std::min(want, limit);
        a -= (want - (b - a)) / 2;
        b = a + want;
    } else if (b <= a) {
        b = a + 1;
    }
    if (b > limit) {
        a -= b - limit;
        b = limit;
    }
    if (a < 0) {
        b = std::min(b - a, limit);
        a = 0;
    }
    return {a, std::max(1, b - a)};
}

/// A soft edge's fade at ``t`` across it: 0 at the edge, 1 where it ends.
/// Its light, ``l``, eases in and out and ``l(t) + l(1 - t)`` is 1, so two
/// edges fading opposite ways over the same width add up to full light; the
/// pixel value giving that light is ``l`` to the power of 1 / ``gamma``.
[[nodiscard]] double ramp(double t, double gamma) noexcept
{
    t = std::clamp(t, 0.0, 1.0);
    const double light = t < 0.5 ? 2.0 * t * t : 1.0 - 2.0 * (1.0 - t) * (1.0 - t);
    return std::pow(light, 1.0 / gamma);
}

/// One axis of the blend: for each of ``dest`` pixels, its factor. Pixels of
/// the target are placed in the composite through the source they are
/// copied (or scaled) from, then on the canvas through the composite's fit.
/// As ``fit_view`` makes them, so the target is not empty and lies inside
/// ``dest``, and ``scale`` is over 0.
struct Axis {
    int dest = 0;
    int target_from = 0;
    int target_length = 0;
    int source_from = 0;
    int source_length = 0;
    double offset = 0.0;
    double scale = 1.0;
    /// The region's edges and its soft edges' widths, in canvas pixels.
    double region_from = 0.0;
    double region_to = 0.0;
    double near_width = 0.0;
    double far_width = 0.0;
};

[[nodiscard]] std::vector<float> axis_factors(const Axis& a, double gamma)
{
    std::vector<float> out(static_cast<std::size_t>(a.dest), 1.0f);
    const double step = static_cast<double>(a.source_length) / a.target_length;
    for (int i = a.target_from; i < a.target_from + a.target_length; ++i) {
        const double in_composite = a.source_from + (i + 0.5 - a.target_from) * step;
        const double on_canvas = (in_composite - a.offset) / a.scale;
        double factor = 1.0;
        if (a.near_width > 0.0) {
            factor *= ramp((on_canvas - a.region_from) / a.near_width, gamma);
        }
        if (a.far_width > 0.0) {
            factor *= ramp((a.region_to - on_canvas) / a.far_width, gamma);
        }
        out[static_cast<std::size_t>(i)] = static_cast<float>(factor);
    }
    return out;
}

}  // namespace

bool CanvasRegion::whole() const noexcept
{
    return *this == CanvasRegion{};
}

bool CanvasRegion::valid() const noexcept
{
    return in_unit(left) && in_unit(top) && in_unit(right) && in_unit(bottom)
           && right - left + k_fraction_slack >= 1.0 / geom::k_max_canvas.width
           && bottom - top + k_fraction_slack >= 1.0 / geom::k_max_canvas.height;
}

bool EdgeBlend::none() const noexcept
{
    return left == 0.0 && right == 0.0 && top == 0.0 && bottom == 0.0;
}

bool EdgeBlend::valid_for(const CanvasRegion& region) const noexcept
{
    // Comparisons written so that NaN fails each.
    return left >= 0.0 && right >= 0.0 && top >= 0.0 && bottom >= 0.0
           && left + right <= region.right - region.left + k_fraction_slack
           && top + bottom <= region.bottom - region.top + k_fraction_slack
           && gamma >= k_min_blend_gamma && gamma <= k_max_blend_gamma;
}

bool is_view_rotation(int degrees) noexcept
{
    return std::ranges::find(k_view_rotations, degrees) != k_view_rotations.end();
}

OutputView as_drawn(const OutputView& view) noexcept
{
    OutputView out;
    if (is_view_rotation(view.rotation)) {
        out.rotation = view.rotation;
    }
    if (!view.region.valid()) {
        return out;
    }
    out.region = view.region;
    if (view.blend.valid_for(view.region)) {
        out.blend = view.blend;
    }
    return out;
}

PixelRect region_pixels(int canvas_w, int canvas_h, const CanvasRegion& region) noexcept
{
    const int cw = std::max(1, canvas_w);
    const int ch = std::max(1, canvas_h);
    const CanvasRegion r = region.valid() ? region : CanvasRegion{};
    const int x0 = std::clamp(rounded(r.left * cw, 0), 0, cw - 1);
    const int x1 = std::clamp(rounded(r.right * cw, cw), x0 + 1, cw);
    const int y0 = std::clamp(rounded(r.top * ch, 0), 0, ch - 1);
    const int y1 = std::clamp(rounded(r.bottom * ch, ch), y0 + 1, ch);
    return {x0, y0, x1 - x0, y1 - y0};
}

ViewFit fit_view(int canvas_w, int canvas_h, const CanvasRegion& region, int dest_w,
                 int dest_h) noexcept
{
    const int cw = std::max(1, canvas_w);
    const int ch = std::max(1, canvas_h);
    const int dw = std::max(1, dest_w);
    const int dh = std::max(1, dest_h);
    const CanvasRegion r = region.valid() ? region : CanvasRegion{};

    ViewFit out;
    out.canvas_width = cw;
    out.canvas_height = ch;
    out.dest_width = dw;
    out.dest_height = dh;

    // The region in canvas pixels; at least 1/7680 of the canvas across, so
    // never 0.
    const double rx0 = r.left * cw;
    const double rx1 = r.right * cw;
    const double ry0 = r.top * ch;
    const double ry1 = r.bottom * ch;
    const double sx = dw / (rx1 - rx0);
    const double sy = dh / (ry1 - ry0);

    // The region kept in shape inside the destination, unless that leaves a
    // bar of a pixel or less each side (rounding, and the even sides video
    // wants, make those): then it fills the destination, a pixel or two taken
    // from beside it.
    double scale = std::min(sx, sy);
    const int tw = std::clamp(rounded((rx1 - rx0) * scale, dw), 1, dw);
    const int th = std::clamp(rounded((ry1 - ry0) * scale, dh), 1, dh);
    if (dw - tw <= 2 && dh - th <= 2) {
        out.target = {0, 0, dw, dh};
    } else {
        out.target = {(dw - tw) / 2, (dh - th) / 2, tw, th};
    }

    // The composite: the whole canvas at that scale, but never more than
    // 4K UHD's pixels, rounding included.
    const double area = static_cast<double>(cw) * static_cast<double>(ch);
    const double cap = std::sqrt(k_max_composite_pixels / area);
    const bool capped = scale > cap;
    int comp_w = rounded(cw * scale, cw);
    int comp_h = rounded(ch * scale, ch);
    if (capped || static_cast<double>(comp_w) * comp_h > k_max_composite_pixels) {
        scale = std::min(scale, cap);
        comp_w = to_int(std::floor(cw * scale), cw);
        comp_h = to_int(std::floor(ch * scale), ch);
    }
    out.composite_width = std::max(1, comp_w);
    out.composite_height = std::max(1, comp_h);
    // A part reaching across the canvas, a pixel or two off the destination's
    // shape, has nothing beside it there to fill with: it keeps that bar,
    // rather than take the picture from its neighbours.
    if (!capped && out.composite_width < out.target.width) {
        out.target.x += (out.target.width - out.composite_width) / 2;
        out.target.width = out.composite_width;
    }
    if (!capped && out.composite_height < out.target.height) {
        out.target.y += (out.target.height - out.composite_height) / 2;
        out.target.height = out.composite_height;
    }

    // The region's place in the composite as the compositor fits the canvas
    // there, which may letterbox it by a fraction of a pixel.
    const CanvasFit fit = fit_canvas(cw, ch, out.composite_width, out.composite_height);
    const Span x = place(rx0, rx1, fit.offset_x, fit.scale, out.composite_width,
                         out.target.width, capped);
    const Span y = place(ry0, ry1, fit.offset_y, fit.scale, out.composite_height,
                         out.target.height, capped);
    out.source = {x.from, y.from, x.length, y.length};
    return out;
}

BlendFactors blend_factors(const OutputView& view, const ViewFit& fit)
{
    const CanvasRegion region = view.region.valid() ? view.region : CanvasRegion{};
    const EdgeBlend& blend = view.blend;
    if (blend.none() || !blend.valid_for(region)) {
        return {};
    }
    const double cw = std::max(1, fit.canvas_width);
    const double ch = std::max(1, fit.canvas_height);
    const CanvasFit placed =
        fit_canvas(fit.canvas_width, fit.canvas_height, fit.composite_width, fit.composite_height);
    BlendFactors out;
    out.columns = axis_factors(
        {.dest = fit.dest_width,
         .target_from = fit.target.x,
         .target_length = fit.target.width,
         .source_from = fit.source.x,
         .source_length = fit.source.width,
         .offset = placed.offset_x,
         .scale = placed.scale,
         .region_from = region.left * cw,
         .region_to = region.right * cw,
         .near_width = blend.left * cw,
         .far_width = blend.right * cw},
        blend.gamma);
    out.rows = axis_factors(
        {.dest = fit.dest_height,
         .target_from = fit.target.y,
         .target_length = fit.target.height,
         .source_from = fit.source.y,
         .source_length = fit.source.height,
         .offset = placed.offset_y,
         .scale = placed.scale,
         .region_from = region.top * ch,
         .region_to = region.bottom * ch,
         .near_width = blend.top * ch,
         .far_width = blend.bottom * ch},
        blend.gamma);
    return out;
}

}  // namespace seventhslide::render
