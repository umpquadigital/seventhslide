#include "seventhslide/canvas/interact.hpp"

#include "named.hpp"
#include "rotate_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::canvas {
namespace {

/// The sides of a box a handle drags.
struct HandleSides {
    bool west = false;
    bool east = false;
    bool north = false;
    bool south = false;
};

[[nodiscard]] constexpr HandleSides sides_of(Handle handle) noexcept
{
    switch (handle) {
    case Handle::N:
        return {.north = true};
    case Handle::NE:
        return {.east = true, .north = true};
    case Handle::E:
        return {.east = true};
    case Handle::SE:
        return {.east = true, .south = true};
    case Handle::S:
        return {.south = true};
    case Handle::SW:
        return {.west = true, .south = true};
    case Handle::W:
        return {.west = true};
    case Handle::NW:
        return {.west = true, .north = true};
    case Handle::None:
    case Handle::Pending:
    case Handle::Move:
        break;
    }
    return {};
}

[[nodiscard]] bool finite_pos(double v) noexcept
{
    return std::isfinite(v);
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
    if (rect.rotation != 0.0) {
        const double ocx = rect.x + rect.w * 0.5;
        const double ocy = rect.y + rect.h * 0.5;
        rotate_about(ocx, ocy, -rect.rotation, x, y);
    }
    return x >= rect.x && y >= rect.y && x <= rect.x + rect.w && y <= rect.y + rect.h;
}

Handle hit_handle(double stage_x, double stage_y, const Rect& canvas_rect, double scale,
                  double hit_px) noexcept
{
    const double s = scale > 0.0 && finite_pos(scale) ? scale : 1.0;
    const double hit = hit_px > 0.0 ? hit_px : k_default_handle_hit;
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
    if (canvas_rect.rotation != 0.0) {
        for (auto& spec : specs) {
            rotate_about(cx, cy, canvas_rect.rotation, spec.hx, spec.hy);
        }
    }
    for (const auto& spec : specs) {
        if (std::abs(stage_x - spec.hx) <= hit && std::abs(stage_y - spec.hy) <= hit) {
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

Rect clamp_rect(Rect rect, geom::CanvasSize canvas, const Limits& limits)
{
    const double hang = limits.overhang >= 0.0 ? limits.overhang : k_overhang;
    const auto [cw, ch] = geom::canvas_or_reference(canvas);
    if (rect.x + rect.w < hang) {
        rect.x = hang - rect.w;
    }
    if (rect.y + rect.h < hang) {
        rect.y = hang - rect.h;
    }
    if (rect.x > cw - hang) {
        rect.x = cw - hang;
    }
    if (rect.y > ch - hang) {
        rect.y = ch - hang;
    }
    return rect;
}

Rect geometry_from_drag(Handle mode, const Rect& start, double dx, double dy,
                        geom::CanvasSize canvas, const Limits& limits)
{
    const double min_w = limits.min_w > 0.0 ? limits.min_w : k_min_width;
    const double min_h = limits.min_h > 0.0 ? limits.min_h : k_min_height;
    Handle effective = mode;
    if (effective == Handle::Pending || effective == Handle::None) {
        effective = Handle::Move;
    }
    Rect next = start;
    if (effective == Handle::Move) {
        next.x = start.x + dx;
        next.y = start.y + dy;
        return clamp_rect(std::move(next), canvas, limits);
    }
    const auto [west, east, north, south] = sides_of(effective);
    // A turned box's handle drags its own sides: the pointer's travel is
    // taken along them.
    double along_w = dx;
    double along_h = dy;
    rotate_about(0.0, 0.0, -start.rotation, along_w, along_h);
    if (west) {
        next.x = start.x + along_w;
        next.w = start.w - along_w;
    }
    if (east) {
        next.w = start.w + along_w;
    }
    if (north) {
        next.y = start.y + along_h;
        next.h = start.h - along_h;
    }
    if (south) {
        next.h = start.h + along_h;
    }
    // No side gets shorter than the minimum, or than it was if it was shorter.
    const double least_w = std::min(min_w, start.w);
    const double least_h = std::min(min_h, start.h);
    if (next.w < least_w) {
        if (west) {
            next.x = start.x + start.w - least_w;
        }
        next.w = least_w;
    }
    if (next.h < least_h) {
        if (north) {
            next.y = start.y + start.h - least_h;
        }
        next.h = least_h;
    }
    if (start.rotation != 0.0) {
        // The box turns about its centre, which the resize moves: placed so,
        // the sides the handle does not hold stay where they are on screen.
        double cx = next.x + next.w / 2.0;
        double cy = next.y + next.h / 2.0;
        rotate_about(start.x + start.w / 2.0, start.y + start.h / 2.0, start.rotation, cx, cy);
        next.x = cx - next.w / 2.0;
        next.y = cy - next.h / 2.0;
    }
    return clamp_rect(std::move(next), canvas, limits);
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

/// Snap the span ``start`` .. ``start + size`` on one axis: its start, centre
/// and end are tried against ``guides``, and the closest within ``threshold``
/// wins, the earlier of those three on a tie. Nothing when none is in reach.
[[nodiscard]] std::optional<SpanSnap> snap_span(double start, double size,
                                                const std::vector<double>& guides,
                                                double threshold)
{
    std::optional<SpanSnap> best;
    double best_dist = threshold + 1.0;
    for (const double offset : {0.0, size / 2.0, size}) {
        const double edge = start + offset;
        const auto g = nearest_snap(edge, guides, threshold);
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
                     geom::CanvasSize canvas, bool enabled, const Limits& limits)
{
    SnapResult out;
    out.rect = rect;
    if (!enabled) {
        out.rect = clamp_rect(out.rect, canvas, limits);
        return out;
    }
    const double thr = limits.snap_threshold > 0.0 ? limits.snap_threshold : k_default_snap;
    // A snapped side gets no shorter than the minimum, or than it is if it is
    // shorter.
    const double least_w = std::min(limits.min_w > 0.0 ? limits.min_w : k_min_width, rect.w);
    const double least_h = std::min(limits.min_h > 0.0 ? limits.min_h : k_min_height, rect.h);
    Handle effective = mode;
    if (effective == Handle::Pending) {
        effective = Handle::Move;
    }
    if (effective == Handle::Move || effective == Handle::None) {
        if (const auto hit = snap_span(rect.x, rect.w, targets.xs, thr)) {
            out.v_guide = hit->guide;
            out.rect.x = hit->start;
        }
        if (const auto hit = snap_span(rect.y, rect.h, targets.ys, thr)) {
            out.h_guide = hit->guide;
            out.rect.y = hit->start;
        }
    } else if (rect.rotation == 0.0) {
        // A turned box's sides do not run along the guides, so its resize
        // does not snap.
        const auto sides = sides_of(effective);
        if (sides.west) {
            if (const auto g = nearest_snap(rect.x, targets.xs, thr)) {
                // The east edge stays: a box at its narrowest stops short of
                // the guide rather than pushing that edge out.
                const double right = rect.x + rect.w;
                if (right - *g >= least_w) {
                    out.rect.x = *g;
                    out.rect.w = right - *g;
                } else {
                    out.rect.w = least_w;
                    out.rect.x = right - least_w;
                }
                out.v_guide = *g;
            }
        }
        if (sides.east) {
            const double right = rect.x + rect.w;
            if (const auto g = nearest_snap(right, targets.xs, thr)) {
                out.rect.w = std::max(least_w, *g - rect.x);
                out.v_guide = *g;
            }
        }
        if (sides.north) {
            if (const auto g = nearest_snap(rect.y, targets.ys, thr)) {
                // The south edge stays, as the east does above.
                const double bottom = rect.y + rect.h;
                if (bottom - *g >= least_h) {
                    out.rect.y = *g;
                    out.rect.h = bottom - *g;
                } else {
                    out.rect.h = least_h;
                    out.rect.y = bottom - least_h;
                }
                out.h_guide = *g;
            }
        }
        if (sides.south) {
            const double bottom = rect.y + rect.h;
            if (const auto g = nearest_snap(bottom, targets.ys, thr)) {
                out.rect.h = std::max(least_h, *g - rect.y);
                out.h_guide = *g;
            }
        }
    }
    out.rect = clamp_rect(out.rect, canvas, limits);
    return out;
}

} // namespace seventhslide::canvas
