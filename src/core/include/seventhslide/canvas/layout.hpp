#pragma once

// Selection-set geometry: bounds, marquee, align, distribute, turn, flip.
//
// One implementation for the Freeform editor and the text-theme designer.
// Coordinates are canvas (design) pixels.

#include "seventhslide/canvas/interact.hpp"
#include "seventhslide/geom/canvas.hpp"

#include <string>
#include <vector>

namespace seventhslide::canvas {

enum class Align {
    Left,
    Center,
    Right,
    Top,
    Middle,
    Bottom,
};

enum class Distribute {
    Horizontal,
    Vertical,
};

enum class FlipAxis {
    Horizontal,
    Vertical,
};

/// Union AABB of ``rects``. Empty input -> a zero rect.
[[nodiscard]] Rect union_bounds(const std::vector<Rect>& rects) noexcept;

/// Ids whose AABB intersects the marquee, front-most first (``objects`` is
/// back-to-front).
[[nodiscard]] std::vector<std::string> hit_marquee(const Rect& marquee,
                                                   const std::vector<Rect>& objects);

/// Translate / scale ``start`` as a block. Resize scales around the union AABB
/// (the dragged handle's opposite corner stays put); each of a turned
/// member's own sides scales as a line along it stretches on screen, which is
/// exact at quarter turns. A move shifts them all alike, no further than
/// leaves each that shows on ``canvas`` ``k_overhang`` of its bounds there; a
/// resize brings each of those back by itself. Locked members freeze the whole
/// set: the start rects are returned unchanged.
[[nodiscard]] std::vector<Rect> geometry_from_drag_many(Handle mode, const std::vector<Rect>& start,
                                                        double dx, double dy,
                                                        geom::CanvasSize canvas);

struct SnapManyResult {
    std::vector<Rect> rects;
    double v_guide = -1;
    double h_guide = -1;
};

/// ``rects`` with their union snapped (``snap_rect``): moved or resized the
/// rest of the way as ``geometry_from_drag_many`` does it. With a locked one
/// among them they stay as they are, on no guide.
[[nodiscard]] SnapManyResult snap_many(const std::vector<Rect>& rects, Handle mode,
                                       const AxisTargets& targets, geom::CanvasSize canvas,
                                       bool enabled);

/// One selected -> align to ``frame`` (the canvas). Two or more -> align to the
/// selection's union.
[[nodiscard]] std::vector<Rect> align_rects(std::vector<Rect> rects, Align align, const Rect& frame);

/// 3+ boxes spaced evenly along an axis, returned in their order along it.
/// No-op for fewer.
[[nodiscard]] std::vector<Rect> distribute_rects(std::vector<Rect> rects, Distribute dist);

/// Translate by ``dx``/``dy``, as far as a move by ``geometry_from_drag_many``
/// goes; a move of nothing leaves the boxes be.
[[nodiscard]] std::vector<Rect> nudge_rects(std::vector<Rect> rects, double dx, double dy,
                                            geom::CanvasSize canvas);

/// Turn ``rects`` ``degrees`` clockwise as one about the mean of their middles,
/// a single box's own: a point that stays put, so turning back brings them
/// back. A set turned off ``canvas`` is brought onto it (``clamp_rect``) whole.
/// A turn of nothing leaves the boxes be.
[[nodiscard]] std::vector<Rect> turn_rects(std::vector<Rect> rects, double degrees,
                                           geom::CanvasSize canvas);

/// ``start`` as the turn handle leaves it, its pointer gone from ``(x0, y0)``
/// to ``(x1, y1)`` (canvas pixels), and the angle to show for it: a single
/// box's own, which is what lands (``to``), or how far several have turned,
/// from -180 to 180. Back where it began, or with a locked one among them, they
/// are as they were.
struct TurnedRects {
    std::vector<Rect> rects;
    double angle = 0;
};
[[nodiscard]] TurnedRects turn_from_drag(const std::vector<Rect>& start, double x0, double y0,
                                         double x1, double y1, TurnTo to,
                                         geom::CanvasSize canvas);

/// Mirror positions around the union center and toggle each rect's flip flag.
/// A single object's box stays put; its ``flip_h`` / ``flip_v`` still toggles.
[[nodiscard]] std::vector<Rect> flip_rects(std::vector<Rect> rects, FlipAxis axis);

} // namespace seventhslide::canvas
