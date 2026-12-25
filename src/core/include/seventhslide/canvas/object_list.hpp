#pragma once

// Operations on one stacking list of canvas objects, which ObjectEditor runs
// for both canvas editors: a Freeform slide (``std::vector<freeform::Object>``)
// and a text theme's design context (``std::vector<theme::Element>``, each
// wrapping an Object).
//
// A list item is anything ``object_of(item)`` maps to a ``canvas::Object``;
// the overloads for Object are below, and each editor provides one for its
// item, found by argument-dependent lookup.
//
// Lists are kept back-to-front: the ends of the vector are the ends of the
// stack.
//
// Seam: plain C++20 (no Qt).

#include "seventhslide/canvas/edit_result.hpp"
#include "seventhslide/canvas/layout.hpp"
#include "seventhslide/canvas/object.hpp"
#include "seventhslide/util/find.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::canvas {

[[nodiscard]] constexpr Object& object_of(Object& obj) noexcept
{
    return obj;
}

[[nodiscard]] constexpr const Object& object_of(const Object& obj) noexcept
{
    return obj;
}

namespace detail {

[[nodiscard]] inline bool holds_id(const std::vector<std::string>& ids, const std::string& id)
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

/// The groups any of ``ids`` belongs to, each once.
template <class List>
[[nodiscard]] std::vector<std::string> groups_of(const List& list,
                                                 const std::vector<std::string>& ids)
{
    std::vector<std::string> groups;
    for (const auto& item : list) {
        const auto& obj = object_of(item);
        if (!obj.group_id.empty() && holds_id(ids, obj.id) && !holds_id(groups, obj.group_id)) {
            groups.push_back(obj.group_id);
        }
    }
    return groups;
}

/// Whether ``op`` moves toward the front of the stack.
[[nodiscard]] constexpr bool moves_up(ZOrderOp op) noexcept
{
    return op == ZOrderOp::ToFront || op == ZOrderOp::Forward;
}

}  // namespace detail

/// The item of ``list`` with ``id``, or null; const when ``list`` is.
template <class List>
[[nodiscard]] auto* list_find(List& list, std::string_view id)
{
    return util::find_by(list, id, [](const auto& item) -> const std::string& {
        return object_of(item).id;
    });
}

/// Any of ``ids`` is locked.
template <class List>
[[nodiscard]] bool list_selection_locked(const List& list, const std::vector<std::string>& ids)
{
    return std::any_of(list.begin(), list.end(), [&](const auto& item) {
        const auto& obj = object_of(item);
        return obj.locked && detail::holds_id(ids, obj.id);
    });
}

/// Any of ``ids`` belongs to a group.
template <class List>
[[nodiscard]] bool list_selection_grouped(const List& list, const std::vector<std::string>& ids)
{
    return std::any_of(list.begin(), list.end(), [&](const auto& item) {
        const auto& obj = object_of(item);
        return !obj.group_id.empty() && detail::holds_id(ids, obj.id);
    });
}

/// True when ``list_reorder(list, ids, op)`` would change the stack: not when
/// ``ids`` are none of it, all of it, or already at the end they move toward.
template <class List>
[[nodiscard]] bool list_can_reorder(const List& list, const std::vector<std::string>& ids,
                                    ZOrderOp op)
{
    return !std::ranges::is_partitioned(list, [&](const auto& item) {
        return detail::holds_id(ids, object_of(item).id) != detail::moves_up(op);
    });
}

/// Move ``ids`` through the stack. The moved items keep their relative order;
/// ``Forward``/``Backward`` step one unselected neighbor at a time so a
/// multi-selection travels as a block. Leaves ``z`` to the caller.
template <class List>
void list_reorder(List& list, const std::vector<std::string>& ids, ZOrderOp op)
{
    const auto picked = [&](const auto& item) { return detail::holds_id(ids, object_of(item).id); };
    switch (op) {
    case ZOrderOp::ToFront:
        std::stable_partition(list.begin(), list.end(), std::not_fn(picked));
        break;
    case ZOrderOp::ToBack:
        std::stable_partition(list.begin(), list.end(), picked);
        break;
    case ZOrderOp::Forward:
        // Top-down so a contiguous selection shifts up together.
        for (std::size_t i = list.size(); i-- > 1;) {
            if (picked(list[i - 1]) && !picked(list[i])) {
                std::swap(list[i - 1], list[i]);
            }
        }
        break;
    case ZOrderOp::Backward:
        for (std::size_t i = 1; i < list.size(); ++i) {
            if (picked(list[i]) && !picked(list[i - 1])) {
                std::swap(list[i], list[i - 1]);
            }
        }
        break;
    }
}

/// Groups that would be left with one member lose the tag.
template <class List>
void list_prune_singleton_groups(List& list)
{
    std::map<std::string, int> counts;
    for (const auto& item : list) {
        if (const auto& gid = object_of(item).group_id; !gid.empty()) {
            counts[gid] += 1;
        }
    }
    for (auto& item : list) {
        auto& obj = object_of(item);
        if (!obj.group_id.empty() && counts[obj.group_id] < 2) {
            obj.group_id.clear();
        }
    }
}

/// Tag ``ids`` with ``group_id`` (flattening any groups they belonged to).
template <class List>
[[nodiscard]] EditResult list_group(List& list, const std::vector<std::string>& ids,
                                    const std::string& group_id)
{
    // Count before writing: a failed call must leave the list untouched.
    const auto found = std::count_if(list.begin(), list.end(), [&](const auto& item) {
        return detail::holds_id(ids, object_of(item).id);
    });
    if (found < 2 || group_id.empty()) {
        return EditResult::fail("select two or more objects to group");
    }
    for (auto& item : list) {
        auto& obj = object_of(item);
        if (detail::holds_id(ids, obj.id)) {
            obj.group_id = group_id;
        }
    }
    list_prune_singleton_groups(list);
    return EditResult::success();
}

/// Clear ``group_id`` on every member of any group that intersects ``ids``.
template <class List>
[[nodiscard]] EditResult list_ungroup(List& list, const std::vector<std::string>& ids)
{
    if (ids.empty()) {
        return EditResult::fail("nothing selected");
    }
    const auto groups = detail::groups_of(list, ids);
    if (groups.empty()) {
        return EditResult::fail("selection is not grouped");
    }
    for (auto& item : list) {
        auto& obj = object_of(item);
        if (detail::holds_id(groups, obj.group_id)) {
            obj.group_id.clear();
        }
    }
    return EditResult::success();
}

template <class List>
[[nodiscard]] EditResult list_set_locked(List& list, const std::vector<std::string>& ids,
                                         bool locked)
{
    if (ids.empty()) {
        return EditResult::fail("nothing selected");
    }
    bool any = false;
    for (auto& item : list) {
        auto& obj = object_of(item);
        if (detail::holds_id(ids, obj.id)) {
            obj.locked = locked;
            any = true;
        }
    }
    return any ? EditResult::success() : EditResult::fail("object not found");
}

/// Remove ``ids``; a group left with one member is dissolved.
template <class List>
[[nodiscard]] EditResult list_erase(List& list, const std::vector<std::string>& ids)
{
    if (ids.empty()) {
        return EditResult::fail("nothing selected");
    }
    const auto before = list.size();
    std::erase_if(list,
                  [&](const auto& item) { return detail::holds_id(ids, object_of(item).id); });
    if (list.size() == before) {
        return EditResult::fail("object not found");
    }
    list_prune_singleton_groups(list);
    return EditResult::success();
}

/// Write geometry for many objects in one pass. Missing ids are skipped; a
/// locked target, or a geometry that is not all numbers, fails the whole call
/// before anything is written. Sizes never drop below 8 px, places and sizes
/// stay within ``k_max_reach``, as a stored object's are read, and a rotation
/// is kept within one turn (``normalized_rotation``).
template <class List>
[[nodiscard]] EditResult list_set_geometries(List& list,
                                             const std::vector<ObjectGeometry>& geometries,
                                             GeometryUnits units)
{
    if (geometries.empty()) {
        return EditResult::fail("nothing selected");
    }
    std::vector<Object*> targets;
    targets.reserve(geometries.size());
    bool any = false;
    for (const auto& g : geometries) {
        if (!std::isfinite(g.x) || !std::isfinite(g.y) || !std::isfinite(g.w)
            || !std::isfinite(g.h) || !std::isfinite(g.rotation)) {
            return EditResult::fail("geometry is not a number");
        }
        auto* item = list_find(list, g.id);
        targets.push_back(item != nullptr ? &object_of(*item) : nullptr);
        if (item == nullptr) {
            continue;
        }
        if (object_of(*item).locked) {
            return EditResult::fail("selection is locked");
        }
        any = true;
    }
    if (!any) {
        return EditResult::fail("object not found");
    }
    const auto unit = [&](double v) {
        return units == GeometryUnits::WholePixels ? std::round(v) : v;
    };
    for (std::size_t i = 0; i < geometries.size(); ++i) {
        Object* obj = targets[i];
        if (obj == nullptr) {
            continue;
        }
        const auto& g = geometries[i];
        obj->x = within_reach(unit(g.x), -k_max_reach);
        obj->y = within_reach(unit(g.y), -k_max_reach);
        obj->w = within_reach(unit(g.w), 8.0);
        obj->h = within_reach(unit(g.h), 8.0);
        obj->rotation = normalized_rotation(g.rotation);
        if (g.has_flip) {
            obj->flip_h = g.flip_h;
            obj->flip_v = g.flip_v;
        }
    }
    return EditResult::success();
}

[[nodiscard]] inline canvas::Rect rect_of(const Object& obj)
{
    canvas::Rect r;
    r.id = obj.id;
    r.x = obj.x;
    r.y = obj.y;
    r.w = obj.w;
    r.h = obj.h;
    r.rotation = obj.rotation;
    r.locked = obj.locked;
    r.flip_h = obj.flip_h;
    r.flip_v = obj.flip_v;
    return r;
}

/// Rects of ``ids``, in selection order; ids not in the list are skipped.
template <class List>
[[nodiscard]] std::vector<canvas::Rect> list_rects(const List& list,
                                                   const std::vector<std::string>& ids)
{
    std::vector<canvas::Rect> out;
    out.reserve(ids.size());
    for (const auto& id : ids) {
        if (const auto* item = list_find(list, id)) {
            out.push_back(rect_of(object_of(*item)));
        }
    }
    return out;
}

/// ``canvas::*_rects`` output back as geometry; ``include_flip`` for a flip.
[[nodiscard]] inline std::vector<ObjectGeometry> geometries_from_rects(
    const std::vector<canvas::Rect>& rects, bool include_flip)
{
    std::vector<ObjectGeometry> out;
    out.reserve(rects.size());
    for (const auto& r : rects) {
        ObjectGeometry g;
        g.id = r.id;
        g.x = r.x;
        g.y = r.y;
        g.w = r.w;
        g.h = r.h;
        g.rotation = r.rotation;
        g.flip_h = r.flip_h;
        g.flip_v = r.flip_v;
        g.has_flip = include_flip;
        out.push_back(std::move(g));
    }
    return out;
}

/// A flipped text box mirrors its alignment too, so the words follow the box.
inline void flip_text_alignment(Object& obj, canvas::FlipAxis axis)
{
    if (obj.type != ObjectType::Text && obj.type != ObjectType::Indicator
        && obj.type != ObjectType::Clock) {
        return;
    }
    if (axis == canvas::FlipAxis::Horizontal) {
        if (obj.text_align == "left") {
            obj.text_align = "right";
        } else if (obj.text_align == "right") {
            obj.text_align = "left";
        }
    } else if (obj.vertical_align == "top") {
        obj.vertical_align = "bottom";
    } else if (obj.vertical_align == "bottom") {
        obj.vertical_align = "top";
    }
}

/// Every id in ``list``, in stacking order.
template <class List>
[[nodiscard]] std::vector<std::string> list_ids(const List& list)
{
    std::vector<std::string> out;
    out.reserve(list.size());
    for (const auto& item : list) {
        out.push_back(object_of(item).id);
    }
    return out;
}

/// Apply a click / marquee to ``selection``: ``ids`` present in ``list`` are
/// expanded to their whole groups, each id once, in stacking order. Not
/// additive: they become the selection. Additive: toggled off when all are
/// already selected, otherwise added.
template <class List>
void list_select(const List& list, std::vector<std::string>& selection,
                 const std::vector<std::string>& ids, bool additive)
{
    const auto groups = detail::groups_of(list, ids);
    std::vector<std::string> expanded;
    for (const auto& item : list) {
        const auto& obj = object_of(item);
        const bool picked =
            detail::holds_id(ids, obj.id) || detail::holds_id(groups, obj.group_id);
        // A damaged document may hold an id twice.
        if (picked && !detail::holds_id(expanded, obj.id)) {
            expanded.push_back(obj.id);
        }
    }
    if (!additive) {
        selection = std::move(expanded);
        return;
    }
    if (expanded.empty()) {
        return;
    }
    const bool all_in = std::all_of(expanded.begin(), expanded.end(), [&](const std::string& id) {
        return detail::holds_id(selection, id);
    });
    if (all_in) {
        std::erase_if(selection,
                      [&](const std::string& id) { return detail::holds_id(expanded, id); });
        return;
    }
    for (auto& id : expanded) {
        if (!detail::holds_id(selection, id)) {
            selection.push_back(std::move(id));
        }
    }
}

}  // namespace seventhslide::canvas
