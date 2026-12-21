#pragma once

// Shrink to fit: the sizes a box's type steps down through, and the search
// for the largest that fits. Text boxes set to shrink (overlay autofit) and
// the body box of an output showing another's slides use it.
//
// Plain C++20 (no Qt).

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace seventhslide::layout {

/// The whole-pixel size ``font_size`` scaled by ``scale`` comes to (1 at least).
[[nodiscard]] int scaled_font_size(int font_size, double scale) noexcept;

/// The scales type of ``font_size`` shrinks through: each step 5% smaller
/// than the one before, rounded to a whole pixel, down to the first at 8 px or
/// under; a step that rounds to the size before it is passed over. None for
/// type at 8 px or under.
[[nodiscard]] std::vector<double> shrink_scales(int font_size);

/**
 * What ``lay_out(scale)`` makes at the largest of ``scales`` whose result
 * ``fits`` takes, else at the smallest. Smaller type never needs more room,
 * so steps 0, 1, 3, 7, ... are tried until one fits, and the gap below it is
 * halved: a box a step or two too full is laid out once or twice more.
 * ``scales`` (``shrink_scales``) must not be empty.
 */
template <class LayOut, class Fits>
[[nodiscard]] auto shrink_to_fit(const std::vector<double>& scales, LayOut lay_out, Fits fits)
{
    using Laid = decltype(lay_out(1.0));
    // Every step below ``lo`` is too big. The steps tried stop at one that
    // fits, ``hi``, or at the last, which is taken fitting or not.
    const std::size_t last = scales.size() - 1;
    std::size_t lo = 0;
    std::size_t hi = 0;
    Laid out{};
    for (std::size_t probe = 0;; probe = std::min(last, probe * 2 + 1)) {
        Laid laid = lay_out(scales[probe]);
        const bool fit = fits(laid);
        if (fit || probe == last) {
            out = std::move(laid);
            if (!fit) {
                return out;
            }
            hi = probe;
            break;
        }
        lo = probe + 1;
    }
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        Laid laid = lay_out(scales[mid]);
        if (fits(laid)) {
            hi = mid;
            out = std::move(laid);
        } else {
            lo = mid + 1;
        }
    }
    return out;
}

}  // namespace seventhslide::layout
