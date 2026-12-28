#pragma once

// What part of its output a destination shows, and the soft edges of a
// projector that overlaps another: an LED wall's tiles each showing their
// part of one output, or projectors side by side blended into one picture.
//
// The output is composited whole, at a size where the part lands on the
// destination's pixels, and the part is taken from that (``fit_view``), so
// every destination of a wall shares one composite and a transition crosses
// the wall as one picture. The soft edges are multiplied in after
// (``blend_factors``), and a screen on its side has the picture turned last.

#include <array>
#include <vector>

namespace seventhslide::render {

/// Part of a canvas, as fractions of its width (``left``, ``right``) and its
/// height (``top``, ``bottom``): the same part whatever size the canvas is
/// set to. Kept by its edges, so two parts that share an edge round it to
/// the same pixel (see ``fit_view``). All of it by default.
struct CanvasRegion {
    double left = 0.0;
    double top = 0.0;
    double right = 1.0;
    double bottom = 1.0;

    /// All of the canvas.
    [[nodiscard]] bool whole() const noexcept;
    /// Every edge in [0, 1], each in order, and at least a pixel of the
    /// largest canvas (``geom::k_max_canvas``) across.
    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] bool operator==(const CanvasRegion&) const noexcept = default;
};

/// Soft edges where projectors overlap. Each width is a fraction of the
/// canvas (``left`` and ``right`` of its width, ``top`` and ``bottom`` of its
/// height), reaching in from that edge of the region. Across it the picture
/// fades out toward the edge, so two projectors that overlap by the same
/// width, each fading its side, light the overlap as brightly as the rest.
struct EdgeBlend {
    double left = 0.0;
    double right = 0.0;
    double top = 0.0;
    double bottom = 0.0;
    /// The display's gamma, which the fade corrects for: the light of the two
    /// adds up, not their pixel values.
    double gamma = 2.2;

    /// No soft edge.
    [[nodiscard]] bool none() const noexcept;
    /// Every width at least 0, the two across each axis no wider together
    /// than ``region``, and the gamma in [1, 3].
    [[nodiscard]] bool valid_for(const CanvasRegion& region) const noexcept;
    [[nodiscard]] bool operator==(const EdgeBlend&) const noexcept = default;
};

/// The turns a destination can give its picture, in degrees clockwise.
inline constexpr std::array k_view_rotations{0, 90, 180, 270};
[[nodiscard]] bool is_view_rotation(int degrees) noexcept;

/// How a destination looks at its output: the part it shows, its soft edges,
/// and its rotation.
struct OutputView {
    CanvasRegion region;
    EdgeBlend blend;
    /// The picture is turned this far clockwise on the destination
    /// (``is_view_rotation``), for a screen mounted on its side or upside down.
    /// Last of all: the part and its soft edges are the output's, upright.
    int rotation = 0;

    /// All of the output, upright and with no soft edge: drawn as the output
    /// is.
    [[nodiscard]] bool whole() const noexcept
    {
        return region.whole() && blend.none() && rotation == 0;
    }
    /// The picture lies on its side: it is as wide as the destination is tall.
    [[nodiscard]] bool on_side() const noexcept { return rotation == 90 || rotation == 270; }
    /// The same not turned.
    [[nodiscard]] OutputView upright() const noexcept { return {region, blend, 0}; }
    [[nodiscard]] bool operator==(const OutputView&) const noexcept = default;
};

/// ``view`` as it is drawn: an invalid region is the whole output with no
/// soft edge, a blend not valid for the region is none, and a rotation that is
/// not one of ``k_view_rotations`` is none.
[[nodiscard]] OutputView as_drawn(const OutputView& view) noexcept;

/// A rectangle of whole pixels.
struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool operator==(const PixelRect&) const noexcept = default;
};

/// ``region`` of a ``canvas_w`` x ``canvas_h`` canvas in its pixels: each
/// edge rounded on its own, so the tiles of a wall add up to the canvas, and
/// at least a pixel each way. An invalid region is the whole canvas, and
/// sizes under 1 are taken as 1.
[[nodiscard]] PixelRect region_pixels(int canvas_w, int canvas_h,
                                      const CanvasRegion& region) noexcept;

/// How a region is drawn on a destination: the whole canvas is composited at
/// ``composite_width`` x ``composite_height``, ``source`` is taken from that,
/// and it is drawn over ``target`` in the destination; the rest of the
/// destination is letterbox. Always:
/// - ``source`` lies inside the composite, and ``target`` inside the
///   destination;
/// - the composite has at most 4K UHD's pixels;
/// - ``source`` is the size of ``target``, so it is copied, unless the
///   composite was kept to that cap: then it is scaled.
struct ViewFit {
    int canvas_width = 0;
    int canvas_height = 0;
    int dest_width = 0;
    int dest_height = 0;
    int composite_width = 0;
    int composite_height = 0;
    PixelRect source;
    PixelRect target;

    [[nodiscard]] bool operator==(const ViewFit&) const noexcept = default;
};

/**
 * Draw ``region`` of a ``canvas_w`` x ``canvas_h`` canvas on a ``dest_w`` x
 * ``dest_h`` destination.
 *
 * The region keeps its shape, letterboxed, unless that would leave no more
 * than a pixel's bar on each side: then it fills the destination with the
 * pixel or two beside it, not resampled to make up the difference (unless
 * the composite was kept to its cap, when ``source`` is scaled anyway). Each
 * edge of ``source`` is rounded on its own, so the tiles of a wall that are a
 * whole number of composite pixels meet exactly. Tiles filling destinations a
 * pixel or two off their shape overlap their neighbours by about that much.
 * An invalid region is drawn whole, and sizes under 1 are taken as 1.
 */
[[nodiscard]] ViewFit fit_view(int canvas_w, int canvas_h, const CanvasRegion& region,
                               int dest_w, int dest_h) noexcept;

/// What each pixel of a destination is multiplied by for its soft edges: the
/// product of its column's factor and its row's. ``columns`` is as long as the
/// destination is wide, ``rows`` as it is tall. 1 away from the soft edges
/// and outside the target.
struct BlendFactors {
    std::vector<float> columns;
    std::vector<float> rows;
};

/// ``view``'s soft edges on a destination drawn by ``fit`` (``fit_view`` of
/// ``view.region``). Each pixel is placed on the canvas where the picture it
/// shows comes from, so two overlapping projectors fade over the same part of
/// the picture. Both empty when the blend is none, or not valid for the
/// region.
[[nodiscard]] BlendFactors blend_factors(const OutputView& view, const ViewFit& fit);

}  // namespace seventhslide::render
