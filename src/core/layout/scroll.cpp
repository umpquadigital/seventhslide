#include "seventhslide/layout/scroll.hpp"

#include <algorithm>
#include <cmath>

namespace seventhslide::layout {
namespace {

/// The box along the way the words go.
[[nodiscard]] double view_of(const OverlayBox& box) noexcept
{
    return box.scroll.sideways() ? box.w : box.h;
}

/// The words along the way they go.
[[nodiscard]] double length_of(const OverlayBox& box, const OverlayLayout& laid) noexcept
{
    if (!box.scroll.sideways()) {
        return laid.height;
    }
    double length = 0.0;
    for (const auto& row : laid.rows) {
        length = std::max(length, row.x + row.width);
    }
    return length;
}

/// How far paint reaches past the words: their effects, and letters that lean.
[[nodiscard]] double overhang_of(const OverlayBox& box) noexcept
{
    return canvas::effects_reach(box.effects) + box.font_size * 0.5;
}

/// How far the front of the first copy has come from the side it comes in by.
[[nodiscard]] double traveled(const OverlayBox& box, std::optional<double> at_ms) noexcept
{
    const bool inside = !at_ms || box.scroll.start == canvas::ScrollStart::Inside;
    return (inside ? view_of(box) : 0.0)
           + box.scroll.speed * std::max(0.0, at_ms.value_or(0.0)) / 1000.0;
}

}  // namespace

std::vector<double> scroll_offsets(const OverlayBox& box, const OverlayLayout& laid,
                                   std::optional<double> at_ms)
{
    const double view = view_of(box);
    const double length = length_of(box, laid);
    std::vector<double> out;
    if (length <= 0.0) {
        return out;
    }
    const double overhang = overhang_of(box);
    const double gone = view + length + overhang;
    const double step = std::max(1.0, length + box.scroll.distance);
    const bool backwards = box.scroll.direction == canvas::ScrollDirection::Right
                           || box.scroll.direction == canvas::ScrollDirection::Down;
    double front = traveled(box, at_ms);
    if (box.scroll.repeat && front >= gone) {
        // The first copy still in the box.
        front -= std::ceil((front - gone) / step) * step;
    }
    for (; front > -overhang; front -= step) {
        if (front < gone) {
            out.push_back(backwards ? front - length : view - front);
        }
        if (!box.scroll.repeat) {
            break;
        }
    }
    return out;
}

bool scroll_over(const OverlayBox& box, const OverlayLayout& laid, double at_ms)
{
    const double length = length_of(box, laid);
    return length <= 0.0
           || (!box.scroll.repeat && traveled(box, at_ms) >= view_of(box) + length + overhang_of(box));
}

}  // namespace seventhslide::layout
