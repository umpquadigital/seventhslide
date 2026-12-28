#include "seventhslide/canvas/layout.hpp"

#include "seventhslide/canvas/object.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace seventhslide::canvas {
namespace {

[[nodiscard]] Rect with_delta(Rect r, double dx, double dy) noexcept
{
    r.x += dx;
    r.y += dy;
    return r;
}

/// ``r``, one of a set whose bounds are resized from ``from`` to ``to``. Its
/// centre keeps its share of the bounds. Each of its own sides scales as a
/// line along it does on screen, so a turned member grows the way the set
/// does.
[[nodiscard]] Rect scaled_into(Rect r, const Rect& from, const Rect& to) noexcept
{
    const double sx = to.w / from.w;
    const double sy = to.h / from.h;
    if (r.rotation == 0.0) {
        r.x = to.x + (r.x - from.x) * sx;
        r.y = to.y + (r.y - from.y) * sy;
        r.w *= sx;
        r.h *= sy;
        return r;
    }
    const double rad = r.rotation * (std::numbers::pi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    const double cx = to.x + (r.x + r.w * 0.5 - from.x) * sx;
    const double cy = to.y + (r.y + r.h * 0.5 - from.y) * sy;
    r.w *= std::hypot(sx * c, sy * s);
    r.h *= std::hypot(sx * s, sy * c);
    r.x = cx - r.w * 0.5;
    r.y = cy - r.h * 0.5;
    return r;
}

/// The mean of the boxes' middles; ``rects`` is not empty.
[[nodiscard]] std::pair<double, double> mean_middle(const std::vector<Rect>& rects) noexcept
{
    double x = 0;
    double y = 0;
    for (const Rect& r : rects) {
        x += r.x + r.w * 0.5;
        y += r.y + r.h * 0.5;
    }
    const auto count = static_cast<double>(rects.size());
    return {x / count, y / count};
}

} // namespace

Rect union_bounds(const std::vector<Rect>& rects) noexcept
{
    if (rects.empty()) {
        return {};
    }
    Rect box = aabb(rects.front());
    double min_x = box.x;
    double min_y = box.y;
    double max_x = box.x + box.w;
    double max_y = box.y + box.h;
    for (std::size_t i = 1; i < rects.size(); ++i) {
        const Rect b = aabb(rects[i]);
        min_x = std::min(min_x, b.x);
        min_y = std::min(min_y, b.y);
        max_x = std::max(max_x, b.x + b.w);
        max_y = std::max(max_y, b.y + b.h);
    }
    Rect out;
    out.x = min_x;
    out.y = min_y;
    out.w = std::max(0.0, max_x - min_x);
    out.h = std::max(0.0, max_y - min_y);
    return out;
}

namespace {

/// ``{x,y,w,h}`` with positive extents, regardless of drag direction.
[[nodiscard]] Rect normalized_rect(Rect rect) noexcept
{
    if (rect.w < 0.0) {
        rect.x += rect.w;
        rect.w = -rect.w;
    }
    if (rect.h < 0.0) {
        rect.y += rect.h;
        rect.h = -rect.h;
    }
    return rect;
}

/// ``rects`` kept on the canvas as one box is (``clamp_rect``), all shifted alike.
[[nodiscard]] std::vector<Rect> kept_whole(std::vector<Rect> rects, geom::CanvasSize canvas)
{
    const Rect box = union_bounds(rects);
    const Rect kept = clamp_rect(box, canvas);
    for (Rect& r : rects) {
        r = with_delta(std::move(r), kept.x - box.x, kept.y - box.y);
    }
    return rects;
}

/// Whether any of ``rect``'s bounds, as it is turned, is on the canvas.
[[nodiscard]] bool shows(const Rect& rect, geom::CanvasSize canvas) noexcept
{
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    const Rect box = aabb(rect);
    return box.x < cw && box.y < ch && box.x + box.w > 0.0 && box.y + box.h > 0.0;
}

/// ``r``, one of a set resized from ``from`` to ``to`` (``scaled_into``), kept
/// on the canvas if it was on it.
[[nodiscard]] Rect resized_in(const Rect& r, const Rect& from, const Rect& to,
                              geom::CanvasSize canvas)
{
    Rect next = scaled_into(r, from, to);
    return shows(r, canvas) ? clamp_rect(std::move(next), canvas) : next;
}

/// ``rects`` all shifted alike by ``dx``/``dy``, only as far as each that
/// shows on the canvas keeps ``k_overhang`` of its bounds there.
[[nodiscard]] std::vector<Rect> moved_whole(std::vector<Rect> rects, double dx, double dy,
                                            geom::CanvasSize canvas)
{
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    const auto hold = [](double by, double at, double length, double room) {
        const double least = std::min(0.0, k_overhang - length - at);
        const double most = std::max(0.0, room - k_overhang - at);
        return std::clamp(by, least, most);
    };
    for (const Rect& r : rects) {
        if (shows(r, canvas)) {
            const Rect box = aabb(r);
            dx = hold(dx, box.x, box.w, cw);
            dy = hold(dy, box.y, box.h, ch);
        }
    }
    for (Rect& r : rects) {
        r = with_delta(std::move(r), dx, dy);
    }
    return kept_whole(std::move(rects), canvas);
}

/// True when the AABBs overlap (touching counts).
[[nodiscard]] bool rects_intersect(const Rect& a, const Rect& b) noexcept
{
    const Rect aa = aabb(a);
    const Rect bb = aabb(b);
    return aa.x <= bb.x + bb.w && bb.x <= aa.x + aa.w && aa.y <= bb.y + bb.h && bb.y <= aa.y + aa.h;
}

} // namespace

std::vector<std::string> hit_marquee(const Rect& marquee, const std::vector<Rect>& objects)
{
    const Rect box = normalized_rect(marquee);
    std::vector<std::string> ids;
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        if (rects_intersect(box, *it)) {
            ids.push_back(it->id);
        }
    }
    return ids;
}

std::vector<Rect> geometry_from_drag_many(Handle mode, const std::vector<Rect>& start, double dx,
                                          double dy, geom::CanvasSize canvas)
{
    if (start.empty() || std::ranges::any_of(start, &Rect::locked)) {
        return start;
    }
    if (start.size() == 1) {
        return {geometry_from_drag(mode, start.front(), dx, dy, canvas)};
    }
    const Rect origin = union_bounds(start);
    if (origin.w <= 0.0 || origin.h <= 0.0) {
        return start;
    }
    if (moves(mode)) {
        return moved_whole(start, dx, dy, canvas);
    }
    const Rect next = geometry_from_drag(mode, origin, dx, dy, canvas);
    std::vector<Rect> out;
    out.reserve(start.size());
    for (const Rect& r : start) {
        out.push_back(resized_in(r, origin, next, canvas));
    }
    return out;
}

SnapManyResult snap_many(const std::vector<Rect>& rects, Handle mode, const AxisTargets& targets,
                         geom::CanvasSize canvas, bool enabled)
{
    SnapManyResult out;
    if (rects.empty() || std::ranges::any_of(rects, &Rect::locked)) {
        out.rects = rects;
        return out;
    }
    if (rects.size() == 1) {
        const auto one = snap_rect(rects.front(), mode, targets, canvas, enabled);
        out.rects = {one.rect};
        out.v_guide = one.v_guide;
        out.h_guide = one.h_guide;
        return out;
    }
    const Rect origin = union_bounds(rects);
    const auto snapped = snap_rect(origin, mode, targets, canvas, enabled);
    out.v_guide = snapped.v_guide;
    out.h_guide = snapped.h_guide;
    if (moves(mode) || !(origin.w > 0.0 && origin.h > 0.0)) {
        out.rects = geometry_from_drag_many(mode, rects, snapped.rect.x - origin.x,
                                            snapped.rect.y - origin.y, canvas);
    } else {
        for (const Rect& r : rects) {
            out.rects.push_back(resized_in(r, origin, snapped.rect, canvas));
        }
    }
    return out;
}

std::vector<Rect> align_rects(std::vector<Rect> rects, Align align, const Rect& frame)
{
    const Rect relative = rects.size() == 1 ? frame : union_bounds(rects);
    for (Rect& r : rects) {
        const Rect box = aabb(r);
        double dx = 0;
        double dy = 0;
        switch (align) {
        case Align::Left:
            dx = relative.x - box.x;
            break;
        case Align::Center:
            dx = (relative.x + relative.w * 0.5) - (box.x + box.w * 0.5);
            break;
        case Align::Right:
            dx = (relative.x + relative.w) - (box.x + box.w);
            break;
        case Align::Top:
            dy = relative.y - box.y;
            break;
        case Align::Middle:
            dy = (relative.y + relative.h * 0.5) - (box.y + box.h * 0.5);
            break;
        case Align::Bottom:
            dy = (relative.y + relative.h) - (box.y + box.h);
            break;
        }
        r.x += dx;
        r.y += dy;
    }
    return rects;
}

std::vector<Rect> distribute_rects(std::vector<Rect> rects, Distribute dist)
{
    if (rects.size() < 3) {
        return rects;
    }
    // The axis the boxes are spread along: a place and a length on it.
    const bool across = dist == Distribute::Horizontal;
    double Rect::*const at = across ? &Rect::x : &Rect::y;
    double Rect::*const length = across ? &Rect::w : &Rect::h;
    std::ranges::sort(rects, {}, [&](const Rect& r) { return aabb(r).*at; });
    const Rect first = aabb(rects.front());
    const Rect last = aabb(rects.back());
    double span = 0;
    for (std::size_t i = 1; i + 1 < rects.size(); ++i) {
        span += aabb(rects[i]).*length;
    }
    const double gap_run = (last.*at) - (first.*at + first.*length);
    const double gap = (gap_run - span) / static_cast<double>(rects.size() - 1);
    double cursor = first.*at + first.*length + gap;
    for (std::size_t i = 1; i + 1 < rects.size(); ++i) {
        Rect& r = rects[i];
        const Rect box = aabb(r);
        r.*at += cursor - box.*at;
        cursor += box.*length + gap;
    }
    return rects;
}

std::vector<Rect> nudge_rects(std::vector<Rect> rects, double dx, double dy,
                              geom::CanvasSize canvas)
{
    if (dx == 0.0 && dy == 0.0) {
        return rects;
    }
    return moved_whole(std::move(rects), dx, dy, canvas);
}

std::vector<Rect> turn_rects(std::vector<Rect> rects, double degrees, geom::CanvasSize canvas)
{
    if (rects.empty() || degrees == 0.0) {
        return rects;
    }
    const auto [cx, cy] = mean_middle(rects);
    const double rad = degrees * (std::numbers::pi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    for (Rect& r : rects) {
        const double dx = r.x + r.w * 0.5 - cx;
        const double dy = r.y + r.h * 0.5 - cy;
        r = with_delta(std::move(r), dx * (c - 1.0) - dy * s, dx * s + dy * (c - 1.0));
        r.rotation = normalized_rotation(r.rotation + degrees);
    }
    return kept_whole(std::move(rects), canvas);
}

TurnedRects turn_from_drag(const std::vector<Rect>& start, double x0, double y0, double x1,
                           double y1, TurnTo to, geom::CanvasSize canvas)
{
    if (start.empty() || std::ranges::any_of(start, &Rect::locked)) {
        return {start, 0.0};
    }
    const bool several = start.size() > 1;
    const double from = several ? 0.0 : start.front().rotation;
    const auto [cx, cy] = mean_middle(start);
    const double turn = turn_between(cx, cy, x0, y0, x1, y1);
    if (std::abs(turn) < 0.5) {
        return {start, from};
    }
    const double angle = landed_turn(from + turn, to);
    auto rects = turn_rects(start, angle - from, canvas);
    if (several) {
        return {std::move(rects), std::remainder(angle, 360.0)};
    }
    rects.front().rotation = angle;  // as it landed, no rounding of the difference
    return {std::move(rects), angle};
}

std::vector<Rect> flip_rects(std::vector<Rect> rects, FlipAxis axis)
{
    const Rect box = union_bounds(rects);
    const double cx = box.x + box.w * 0.5;
    const double cy = box.y + box.h * 0.5;
    for (Rect& r : rects) {
        r.rotation = -r.rotation;
        if (axis == FlipAxis::Horizontal) {
            r.x = 2.0 * cx - r.x - r.w;
            r.flip_h = !r.flip_h;
        } else {
            r.y = 2.0 * cy - r.y - r.h;
            r.flip_v = !r.flip_v;
        }
    }
    return rects;
}

} // namespace seventhslide::canvas
