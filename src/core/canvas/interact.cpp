#include "seventhslide/canvas/interact.hpp"

#include "named.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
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

/// Each handle's name; None, the first, is no name and what an unknown one reads as.
constexpr Named<Handle> k_handle_names[] = {
    {Handle::None, ""},  {Handle::Pending, "pending"}, {Handle::Move, "move"}, {Handle::N, "n"},
    {Handle::NE, "ne"},  {Handle::E, "e"},             {Handle::SE, "se"},     {Handle::S, "s"},
    {Handle::SW, "sw"},  {Handle::W, "w"},             {Handle::NW, "nw"},
};
static_assert(std::size(k_handle_names) == static_cast<std::size_t>(Handle::NW) + 1);

} // namespace

std::string_view to_string(Handle handle) noexcept
{
    return name_of(k_handle_names, handle);
}

Handle handle_from_string(std::string_view s) noexcept
{
    return value_of(k_handle_names, s);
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
    const double x = canvas_rect.x;
    const double y = canvas_rect.y;
    const double w = canvas_rect.w;
    const double h = canvas_rect.h;
    const double cx = (x + w / 2.0) * s;
    const double cy = (y + h / 2.0) * s;
    struct Spec {
        Handle handle;
        double hx;
        double hy;
    };
    Spec specs[] = {
        {Handle::NW, x * s, y * s},
        {Handle::N, (x + w / 2.0) * s, y * s},
        {Handle::NE, (x + w) * s, y * s},
        {Handle::E, (x + w) * s, (y + h / 2.0) * s},
        {Handle::SE, (x + w) * s, (y + h) * s},
        {Handle::S, (x + w / 2.0) * s, (y + h) * s},
        {Handle::SW, x * s, (y + h) * s},
        {Handle::W, x * s, (y + h / 2.0) * s},
    };
    for (auto& spec : specs) {
        rotate_about(cx, cy, canvas_rect.rotation, spec.hx, spec.hy);
        if (std::abs(stage_x - spec.hx) <= k_handle_hit
            && std::abs(stage_y - spec.hy) <= k_handle_hit) {
            return spec.handle;
        }
    }
    return Handle::None;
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
    rect.x = std::min(std::max(rect.x, k_overhang - rect.w), cw - k_overhang);
    rect.y = std::min(std::max(rect.y, k_overhang - rect.h), ch - k_overhang);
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
        out.xs.push_back(obj.x);
        out.xs.push_back(obj.x + obj.w / 2.0);
        out.xs.push_back(obj.x + obj.w);
        out.ys.push_back(obj.y);
        out.ys.push_back(obj.y + obj.h / 2.0);
        out.ys.push_back(obj.y + obj.h);
    }
    return out;
}

std::optional<double> nearest_snap(double value, const std::vector<double>& targets,
                                   double threshold) noexcept
{
    std::optional<double> best;
    double best_dist = threshold + 1.0;
    for (double t : targets) {
        const double d = std::abs(value - t);
        if (d <= threshold && d < best_dist) {
            best_dist = d;
            best = t;
        }
    }
    return best;
}

namespace {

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
        const auto g = nearest_snap(edge, guides, k_snap_distance);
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
    // One axis of the box: a move snaps it whole, a resize the side the handle
    // holds. The side opposite stays: a box at its narrowest stops short of the
    // guide rather than pushing that side out.
    const auto snap = [&](double Rect::*at, double Rect::*length, int side,
                          const std::vector<double>& guides, double least, double& guide) {
        const double start = rect.*at;
        const double end = start + rect.*length;
        if (moves(mode)) {
            if (const auto hit = snap_span(start, rect.*length, guides)) {
                guide = hit->guide;
                out.rect.*at = hit->start;
            }
            return;
        }
        if (side == 0) {
            return;
        }
        const auto g = nearest_snap(side < 0 ? start : end, guides, k_snap_distance);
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
