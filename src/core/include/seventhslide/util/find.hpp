#pragma once

// Look an element up by one of its fields, or by an index that may be out of
// range.
//
// Plain C++20 (no Qt).

#include <algorithm>
#include <functional>
#include <memory>
#include <ranges>
#include <type_traits>
#include <utility>

namespace seventhslide::util {

/**
 * The first element of ``range`` whose ``proj`` equals ``key``, or null.
 *
 * ``proj`` is usually a data member, as in ``find_by(stacks, id, &StackDef::id)``.
 * The pointer is const exactly when ``range`` is, so a const and a mutable
 * lookup are the same call. A temporary container is refused at compile
 * time: the pointer would outlive it.
 */
template <std::ranges::forward_range Range, typename Key, typename Proj = std::identity>
    requires std::is_lvalue_reference_v<Range> || std::ranges::borrowed_range<Range>
[[nodiscard]] auto find_by(Range&& range, const Key& key, Proj proj = {})
{
    const auto it = std::ranges::find(range, key, std::move(proj));
    return it == std::ranges::end(range) ? nullptr : std::addressof(*it);
}

/// The element at ``index`` of ``range``, or null when there is none. Const
/// as ``find_by``'s is, and a temporary container is refused as there.
template <std::ranges::random_access_range Range>
    requires std::ranges::sized_range<Range>
             && (std::is_lvalue_reference_v<Range> || std::ranges::borrowed_range<Range>)
[[nodiscard]] constexpr auto at(Range&& range, int index) noexcept
{
    return index >= 0 && std::cmp_less(index, std::ranges::size(range))
               ? std::addressof(std::ranges::begin(range)[index])
               : nullptr;
}

}  // namespace seventhslide::util
