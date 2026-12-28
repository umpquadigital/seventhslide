#pragma once

// Canvas pointer interaction: hit-test, drag/resize, turn, clamp, snap.
//
// One implementation for the Freeform editor and the text-theme designer.
// Coordinates: geometry is in canvas (design) pixels. ``scale`` maps those onto
// the stage; handle hits are tested in stage pixels.

#include "seventhslide/canvas/enum_names.hpp"
#include "seventhslide/geom/canvas.hpp"

#include <cstddef>
#include <iterator>
#include <string>
#include <vector>

namespace seventhslide::canvas {

/// The least a resize makes each side.
inline constexpr double k_min_width = 40.0;
inline constexpr double k_min_height = 24.0;
/// Keep at least this much of the box on-canvas (allows slight overhang).
inline constexpr double k_overhang = 20.0;
/// How near a guide a box snaps to it, in canvas pixels.
inline constexpr double k_snap_distance = 10.0;
/// How near a handle a press takes it, in stage pixels.
inline constexpr double k_handle_hit = 10.0;
/// How far the turn handle stands from the box's edge, in stage pixels.
inline constexpr double k_turn_reach = 26.0;
/// How near a multiple of ``k_turn_catch`` degrees a turned box is taken to it.
inline constexpr double k_turn_snap = 3.0;
inline constexpr double k_turn_catch = 45.0;
/// The steps a turn held to steps goes in, in degrees.
inline constexpr double k_turn_step = 15.0;

enum class Handle {
    None,
    Pending,
    Move,
    N,
    NE,
    E,
    SE,
    S,
    SW,
    W,
    NW,
    Turn,
};

/// Each handle's name; None, the first, is no name and what an unknown one reads as.
inline constexpr util::Named<Handle> k_handle_names[] = {
    {Handle::None, ""},  {Handle::Pending, "pending"}, {Handle::Move, "move"}, {Handle::N, "n"},
    {Handle::NE, "ne"},  {Handle::E, "e"},             {Handle::SE, "se"},     {Handle::S, "s"},
    {Handle::SW, "sw"},  {Handle::W, "w"},             {Handle::NW, "nw"},
    {Handle::Turn, "turn"},
};
static_assert(std::size(k_handle_names) == static_cast<std::size_t>(Handle::Turn) + 1);
[[nodiscard]] constexpr const auto& enum_names(Handle) noexcept { return k_handle_names; }

/// Whether a drag of ``handle`` moves the box: it holds no side to resize by.
[[nodiscard]] constexpr bool moves(Handle handle) noexcept
{
    return handle == Handle::None || handle == Handle::Pending || handle == Handle::Move;
}

struct Rect {
    std::string id;
    double x = 0;
    double y = 0;
    double w = 100;
    double h = 100;
    double rotation = 0;
    bool locked = false;
    bool flip_h = false;
    bool flip_v = false;

    [[nodiscard]] bool operator==(const Rect&) const noexcept = default;
};

struct AxisTargets {
    std::vector<double> xs;
    std::vector<double> ys;
};

struct SnapResult {
    Rect rect;
    double v_guide = -1;
    double h_guide = -1;
};

/// Axis-aligned bounds of a possibly rotated rect.
[[nodiscard]] Rect aabb(const Rect& rect) noexcept;

[[nodiscard]] bool point_in_rect(double cx, double cy, const Rect& rect) noexcept;

/// Stage-pixel hit against the eight resize handles of a canvas rect.
/// Handle positions follow ``rotation`` (degrees, Qt-clockwise).
[[nodiscard]] Handle hit_handle(double stage_x, double stage_y, const Rect& canvas_rect,
                                double scale) noexcept;

/// Where a box's turn handle is on the stage, in stage pixels, and where its
/// stem leaves the box: the middle of its top or bottom side.
struct TurnHandle {
    double x = 0;
    double y = 0;
    double from_x = 0;
    double from_y = 0;
};

/// The turn handle of ``rect`` drawn at ``scale``: ``k_turn_reach`` over its
/// top side or, with no room there, under its bottom one, else as far inside
/// either. Where none of those will do, the place on the stage nearest to over
/// it that does: whole on the stage, its middle on no resize handle and clear of
/// the box's.
[[nodiscard]] TurnHandle turn_handle(const Rect& rect, double scale,
                                     geom::CanvasSize canvas) noexcept;

/// The clockwise degrees, in [-180, 180], a pointer going from ``(x0, y0)`` to
/// ``(x1, y1)`` turns about ``(cx, cy)``; 0 for one that is on it.
[[nodiscard]] double turn_between(double cx, double cy, double x0, double y0, double x1,
                                  double y1) noexcept;

/// The handle of a level box that points the way ``handle`` does on one turned
/// ``degrees``, the nearest of the eight: the top one of a box turned a quarter
/// points right. Any other handle is itself.
[[nodiscard]] Handle turned_handle(Handle handle, double degrees) noexcept;

/// How a turn by the handle lands.
enum class TurnTo {
    Degree,  ///< on whole degrees
    Catch,   ///< on whole degrees, and on a multiple of ``k_turn_catch`` near one
    Step,    ///< on multiples of ``k_turn_step``
};
[[nodiscard]] double landed_turn(double degrees, TurnTo to) noexcept;

/// Front-most object whose box contains ``(cx, cy)``. ``objects`` is back-to-front
/// (paint order); search walks it in reverse. Rotation is honoured.
[[nodiscard]] const Rect* hit_object(double cx, double cy, const std::vector<Rect>& objects);

/// ``rect`` shifted so at least ``k_overhang`` of its bounds, as it is turned,
/// stays on ``canvas``; its size is kept.
[[nodiscard]] Rect clamp_rect(Rect rect, geom::CanvasSize canvas);

/// ``start`` moved (``moves(mode)``), or resized by the sides ``mode`` holds, by
/// ``dx``/``dy`` canvas pixels, then clamped. A move keeps the size. A resize
/// makes no side shorter than the minimum, or than it was if it was shorter; a
/// turned box resizes along its own sides, and the sides its handle does not
/// hold stay where they are on screen.
[[nodiscard]] Rect geometry_from_drag(Handle mode, const Rect& start, double dx, double dy,
                                      geom::CanvasSize canvas);

/// Canvas edges and center plus every other object's edges and centers, a
/// turned one's those of its bounds.
[[nodiscard]] AxisTargets snap_axis_targets(geom::CanvasSize canvas,
                                            const std::vector<Rect>& objects,
                                            const std::vector<std::string>& exclude_ids);

/**
 * ``rect`` snapped to ``targets`` and then clamped to ``canvas``. A move
 * (``moves(mode)``) tries the box's start, center and end on each axis and takes
 * the closest within the snap distance, the earlier on a tie (a turned box's
 * are its bounds'); a resize snaps only the edges its handle holds, keeping the
 * minimum size, or the side's own size when it is thinner, and a turned box's
 * resize does not snap. The guides that won are returned for the stage to draw
 * (-1 for none). With ``enabled`` false the rect is only clamped.
 */
[[nodiscard]] SnapResult snap_rect(const Rect& rect, Handle mode, const AxisTargets& targets,
                                   geom::CanvasSize canvas, bool enabled);

} // namespace seventhslide::canvas
