#pragma once

// Selection-set geometry: bounds, marquee, align, distribute, flip.
//
// One implementation for the Freeform editor and the text-theme designer.
// Coordinates are canvas (design) pixels. Seam: plain C++20 (no Qt).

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

/// Axis-aligned bounds of a possibly rotated rect.
[[nodiscard]] Rect aabb(const Rect& rect) noexcept;

/// Union AABB of ``rects``. Empty input -> a zero rect.
[[nodiscard]] Rect union_bounds(const std::vector<Rect>& rects) noexcept;

/// ``{x,y,w,h}`` with positive extents, regardless of drag direction.
[[nodiscard]] Rect normalized_rect(Rect rect) noexcept;

/// True when the AABBs overlap (touching counts).
[[nodiscard]] bool rects_intersect(const Rect& a, const Rect& b) noexcept;

/// Ids whose AABB intersects the marquee, front-most first (``objects`` is
/// back-to-front).
[[nodiscard]] std::vector<std::string> hit_marquee(const Rect& marquee,
                                                   const std::vector<Rect>& objects);

/// Translate / scale ``start`` as a block. Resize scales around the union AABB
/// (the dragged handle's opposite corner stays put); each of a turned
/// member's own sides scales as a line along it stretches on screen, which is
/// exact at quarter turns. Members keep their sizes on a move. Locked members
/// freeze the whole set: the start rects are returned unchanged.
[[nodiscard]] std::vector<Rect> geometry_from_drag_many(Handle mode, const std::vector<Rect>& start,
                                                        double dx, double dy,
                                                        geom::CanvasSize canvas);

struct SnapManyResult {
    std::vector<Rect> rects;
    double v_guide = -1;
    double h_guide = -1;
};

/// ``rects`` with their union snapped (``snap_rect``), each then kept on
/// ``canvas``. A move shifts them all alike, a resize scales them with the
/// union. With a locked one among them they stay as they are, on no guide.
[[nodiscard]] SnapManyResult snap_many(const std::vector<Rect>& rects, Handle mode,
                                       const AxisTargets& targets, geom::CanvasSize canvas,
                                       bool enabled);

/// One selected -> align to ``frame`` (the canvas). Two or more -> align to the
/// selection's union.
[[nodiscard]] std::vector<Rect> align_rects(std::vector<Rect> rects, Align align, const Rect& frame);

/// Even spacing of 3+ boxes along an axis. No-op for fewer.
[[nodiscard]] std::vector<Rect> distribute_rects(std::vector<Rect> rects, Distribute dist);

/// Translate by ``dx``/``dy`` and clamp; a move of nothing leaves the boxes be.
[[nodiscard]] std::vector<Rect> nudge_rects(std::vector<Rect> rects, double dx, double dy,
                                            geom::CanvasSize canvas);

/// Mirror positions around the union center and toggle each rect's flip flag.
/// A single object's box stays put; its ``flip_h`` / ``flip_v`` still toggles.
[[nodiscard]] std::vector<Rect> flip_rects(std::vector<Rect> rects, FlipAxis axis);

} // namespace seventhslide::canvas
