#include "seventhslide/canvas/interact.hpp"

#include "seventhslide/canvas/object.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::canvas {
namespace {

/// The side a handle drags on each axis: -1 the west or north one, 1 the east
/// or south one, 0 neither.
struct HandleSides {
    int x = 0;
    int y = 0;
};

[[nodiscard]] constexpr HandleSides sides_of(Handle handle) noexcept
{
    switch (handle) {
    case Handle::N:
        return {0, -1};
    case Handle::NE:
        return {1, -1};
    case Handle::E:
        return {1, 0};
    case Handle::SE:
        return {1, 1};
    case Handle::S:
        return {0, 1};
    case Handle::SW:
        return {-1, 1};
    case Handle::W:
        return {-1, 0};
    case Handle::NW:
        return {-1, -1};
    case Handle::None:
    case Handle::Pending:
    case Handle::Move:
    case Handle::Turn:
        break;
    }
    return {};
}

/// ``(x, y)`` turned ``degrees`` clockwise (y down) about ``(cx, cy)``.
void rotate_about(double cx, double cy, double degrees, double& x, double& y) noexcept
{
    if (degrees == 0.0) {
        return;
    }
    const double rad = degrees * (std::numbers::pi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    const double dx = x - cx;
    const double dy = y - cy;
    x = cx + dx * c - dy * s;
    y = cy + dx * s + dy * c;
}

} // namespace

Rect aabb(const Rect& rect) noexcept
{
    if (rect.rotation == 0.0) {
        return rect;
    }
    const double rad = rect.rotation * (std::numbers::pi / 180.0);
    const double c = std::abs(std::cos(rad));
    const double s = std::abs(std::sin(rad));
    Rect out = rect;
    out.w = rect.w * c + rect.h * s;
    out.h = rect.w * s + rect.h * c;
    out.x = rect.x + (rect.w - out.w) * 0.5;
    out.y = rect.y + (rect.h - out.h) * 0.5;
    out.rotation = 0;
    return out;
}

bool point_in_rect(double cx, double cy, const Rect& rect) noexcept
{
    double x = cx;
    double y = cy;
    rotate_about(rect.x + rect.w * 0.5, rect.y + rect.h * 0.5, -rect.rotation, x, y);
    return x >= rect.x && y >= rect.y && x <= rect.x + rect.w && y <= rect.y + rect.h;
}

Handle hit_handle(double stage_x, double stage_y, const Rect& canvas_rect, double scale) noexcept
{
    const double s = scale > 0.0 && std::isfinite(scale) ? scale : 1.0;
    const double cx = (canvas_rect.x + canvas_rect.w / 2.0) * s;
    const double cy = (canvas_rect.y + canvas_rect.h / 2.0) * s;
    for (const Handle handle : {Handle::NW, Handle::N, Handle::NE, Handle::E, Handle::SE, Handle::S,
                                Handle::SW, Handle::W}) {
        const auto sides = sides_of(handle);
        double hx = cx + sides.x * canvas_rect.w / 2.0 * s;
        double hy = cy + sides.y * canvas_rect.h / 2.0 * s;
        rotate_about(cx, cy, canvas_rect.rotation, hx, hy);
        if (std::abs(stage_x - hx) <= k_handle_hit && std::abs(stage_y - hy) <= k_handle_hit) {
            return handle;
        }
    }
    return Handle::None;
}

TurnHandle turn_handle(const Rect& rect, double scale, geom::CanvasSize canvas) noexcept
{
    const double s = scale > 0.0 && std::isfinite(scale) ? scale : 1.0;
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    const double cx = (rect.x + rect.w / 2.0) * s;
    const double cy = (rect.y + rect.h / 2.0) * s;
    const double half = rect.h / 2.0 * s;
    // ``reach`` out from the box's side ``up`` (1) or down (-1) from its middle.
    const auto standing = [&](double up, double reach) {
        TurnHandle at{.x = cx, .y = cy - up * (half + reach), .from_x = cx, .from_y = cy - up * half};
        rotate_about(cx, cy, rect.rotation, at.x, at.y);
        rotate_about(cx, cy, rect.rotation, at.from_x, at.from_y);
        return at;
    };
    // Whole on the stage, clear of the resize handles and of the middle the
    // box is turned about.
    const auto clear = [&](const TurnHandle& at) {
        return at.x >= k_handle_hit && at.y >= k_handle_hit && at.x <= cw * s - k_handle_hit
            && at.y <= ch * s - k_handle_hit && std::hypot(at.x - cx, at.y - cy) >= k_turn_reach
            && hit_handle(at.x, at.y, rect, s) == Handle::None;
    };
    for (const double reach : {k_turn_reach, -k_turn_reach}) {
        for (const double up : {1.0, -1.0}) {
            const TurnHandle at = standing(up, reach);
            if (clear(at)) {
                return at;
            }
        }
    }
    const TurnHandle over = standing(1.0, k_turn_reach);
    TurnHandle best = over;
    double nearest = std::numeric_limits<double>::infinity();
    for (int row = 1; row * k_handle_hit < ch * s; ++row) {
        for (int column = 1; column * k_handle_hit < cw * s; ++column) {
            TurnHandle at = over;
            at.x = column * k_handle_hit;
            at.y = row * k_handle_hit;
            const double away = std::hypot(at.x - over.x, at.y - over.y);
            if (away < nearest && clear(at)) {
                nearest = away;
                best = at;
            }
        }
    }
    return best;
}

double turn_between(double cx, double cy, double x0, double y0, double x1, double y1) noexcept
{
    const double ax = x0 - cx;
    const double ay = y0 - cy;
    const double bx = x1 - cx;
    const double by = y1 - cy;
    if ((ax == 0.0 && ay == 0.0) || (bx == 0.0 && by == 0.0)) {
        return 0.0;
    }
    return std::atan2(ax * by - ay * bx, ax * bx + ay * by) * (180.0 / std::numbers::pi);
}

Handle turned_handle(Handle handle, double degrees) noexcept
{
    constexpr Handle around[] = {Handle::N, Handle::NE, Handle::E, Handle::SE,
                                 Handle::S, Handle::SW, Handle::W, Handle::NW};
    const auto* at = std::ranges::find(around, handle);
    if (at == std::end(around)) {
        return handle;
    }
    const auto eighths = static_cast<std::size_t>(std::lround(normalized_rotation(degrees) / 45.0));
    return around[(static_cast<std::size_t>(at - std::begin(around)) + eighths) % std::size(around)];
}

double landed_turn(double degrees, TurnTo to) noexcept
{
    const auto nearest = [degrees](double step) { return std::round(degrees / step) * step; };
    double landed = nearest(1.0);
    if (to == TurnTo::Step) {
        landed = nearest(k_turn_step);
    } else if (to == TurnTo::Catch && std::abs(degrees - nearest(k_turn_catch)) <= k_turn_snap) {
        landed = nearest(k_turn_catch);
    }
    return normalized_rotation(landed);
}

const Rect* hit_object(double cx, double cy, const std::vector<Rect>& objects)
{
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        if (point_in_rect(cx, cy, *it)) {
            return &*it;
        }
    }
    return nullptr;
}

Rect clamp_rect(Rect rect, geom::CanvasSize canvas)
{
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    const Rect box = aabb(rect);
    const auto held = [](double at, double length, double room) {
        return std::min(std::max(at, k_overhang - length), room - k_overhang);
    };
    // A turned box's bounds start beside its own corner, by as much as before.
    rect.x = held(box.x, box.w, cw) + (rect.x - box.x);
    rect.y = held(box.y, box.h, ch) + (rect.y - box.y);
    return rect;
}

Rect geometry_from_drag(Handle mode, const Rect& start, double dx, double dy,
                        geom::CanvasSize canvas)
{
    Rect next = start;
    if (moves(mode)) {
        next.x = start.x + dx;
        next.y = start.y + dy;
        return clamp_rect(std::move(next), canvas);
    }
    // A turned box's handle drags its own sides: the pointer's travel is
    // taken along them.
    double along_w = dx;
    double along_h = dy;
    rotate_about(0.0, 0.0, -start.rotation, along_w, along_h);
    // No side gets shorter than ``least``, or than it was if it was shorter,
    // and the side opposite the dragged one stays.
    const auto drag = [&](double Rect::*at, double Rect::*length, int side, double along,
                          double least) {
        if (side == 0) {
            return;
        }
        next.*length =
            std::max(start.*length + side * along, std::min(least, start.*length));
        if (side < 0) {
            next.*at = start.*at + (start.*length - next.*length);
        }
    };
    const auto sides = sides_of(mode);
    drag(&Rect::x, &Rect::w, sides.x, along_w, k_min_width);
    drag(&Rect::y, &Rect::h, sides.y, along_h, k_min_height);
    if (start.rotation != 0.0) {
        // The box turns about its center, which the resize moves: placed so,
        // the sides the handle does not hold stay where they are on screen.
        double cx = next.x + next.w / 2.0;
        double cy = next.y + next.h / 2.0;
        rotate_about(start.x + start.w / 2.0, start.y + start.h / 2.0, start.rotation, cx, cy);
        next.x = cx - next.w / 2.0;
        next.y = cy - next.h / 2.0;
    }
    return clamp_rect(std::move(next), canvas);
}

AxisTargets snap_axis_targets(geom::CanvasSize canvas, const std::vector<Rect>& objects,
                              const std::vector<std::string>& exclude_ids)
{
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    AxisTargets out;
    // Canvas targets come first, so on an equal-distance tie the canvas guide
    // wins over a sibling's.
    out.xs = {0.0, cw / 2.0, static_cast<double>(cw)};
    out.ys = {0.0, ch / 2.0, static_cast<double>(ch)};
    for (const auto& obj : objects) {
        if (std::find(exclude_ids.begin(), exclude_ids.end(), obj.id) != exclude_ids.end()) {
            continue;
        }
        const Rect box = aabb(obj);
        out.xs.push_back(box.x);
        out.xs.push_back(box.x + box.w / 2.0);
        out.xs.push_back(box.x + box.w);
        out.ys.push_back(box.y);
        out.ys.push_back(box.y + box.h / 2.0);
        out.ys.push_back(box.y + box.h);
    }
    return out;
}

namespace {

/// The guide nearest to ``value`` within the snap distance, the first on a tie.
[[nodiscard]] std::optional<double> nearest_snap(double value, const std::vector<double>& guides)
{
    const auto best = std::ranges::min_element(
        guides, {}, [&](double guide) { return std::abs(value - guide); });
    if (best != guides.end() && std::abs(value - *best) <= k_snap_distance) {
        return *best;
    }
    return std::nullopt;
}

/// Where one axis of a moving box snaps: the guide it meets, and the box's
/// new start on that axis.
struct SpanSnap {
    double guide = 0;
    double start = 0;
};

/// Snap the span ``start`` .. ``start + size`` on one axis: its start, center
/// and end are tried against ``guides``, and the closest within the snap
/// distance wins, the earlier of those three on a tie. Nothing when none is in
/// reach.
[[nodiscard]] std::optional<SpanSnap> snap_span(double start, double size,
                                                const std::vector<double>& guides)
{
    std::optional<SpanSnap> best;
    double best_dist = k_snap_distance + 1.0;
    for (const double offset : {0.0, size / 2.0, size}) {
        const double edge = start + offset;
        const auto g = nearest_snap(edge, guides);
        if (!g) {
            continue;
        }
        const double dist = std::abs(edge - *g);
        if (dist < best_dist) {
            best_dist = dist;
            best = SpanSnap{*g, *g - offset};
        }
    }
    return best;
}

} // namespace

SnapResult snap_rect(const Rect& rect, Handle mode, const AxisTargets& targets,
                     geom::CanvasSize canvas, bool enabled)
{
    SnapResult out;
    out.rect = rect;
    const Rect bounds = aabb(rect);
    // One axis of the box: a move snaps it whole, a resize the side the handle
    // holds. The side opposite stays: a box at its narrowest stops short of the
    // guide rather than pushing that side out.
    const auto snap = [&](double Rect::*at, double Rect::*length, int side,
                          const std::vector<double>& guides, double least, double& guide) {
        if (moves(mode)) {
            if (const auto hit = snap_span(bounds.*at, bounds.*length, guides)) {
                guide = hit->guide;
                out.rect.*at = hit->start + (rect.*at - bounds.*at);
            }
            return;
        }
        const double start = rect.*at;
        const double end = start + rect.*length;
        if (side == 0) {
            return;
        }
        const auto g = nearest_snap(side < 0 ? start : end, guides);
        if (!g) {
            return;
        }
        guide = *g;
        least = std::min(least, rect.*length);
        out.rect.*length = std::max(side < 0 ? end - *g : *g - start, least);
        if (side < 0) {
            out.rect.*at = std::min(*g, end - least);
        }
    };
    // A turned box's sides do not run along the guides, so its resize does
    // not snap.
    if (enabled && (moves(mode) || rect.rotation == 0.0)) {
        const auto sides = sides_of(mode);
        snap(&Rect::x, &Rect::w, sides.x, targets.xs, k_min_width, out.v_guide);
        snap(&Rect::y, &Rect::h, sides.y, targets.ys, k_min_height, out.h_guide);
    }
    out.rect = clamp_rect(std::move(out.rect), canvas);
    return out;
}

} // namespace seventhslide::canvas
