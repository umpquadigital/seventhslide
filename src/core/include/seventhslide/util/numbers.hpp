#pragma once

// A number read from outside (a stored or synced JSON value, another
// program's output) made a whole number. A cast of a double to an integer type
// that cannot hold it is undefined behaviour, so every such conversion goes
// through ``int_from``, which says when the value does not fit
// (``tools/json_int_casts.py`` checks for casts that skip it).
//
// Plain C++20 (no Qt).

#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>

namespace seventhslide::util {

/// ``v`` truncated toward zero when ``Int`` holds the result; nullopt for NaN,
/// an infinity, or a number past ``Int``'s range. Round first for the nearest
/// whole number.
template <std::integral Int = int>
[[nodiscard]] constexpr std::optional<Int> int_from(double v) noexcept
{
    // Both ends are powers of two (or one less), which a double holds exactly:
    // the lowest value as it is, and one past the highest.
    constexpr double low = static_cast<double>(std::numeric_limits<Int>::min());
    constexpr double past_high =
        static_cast<double>(std::numeric_limits<Int>::max() / 2 + 1) * 2.0;
    if (!(v > low - 1.0 && v < past_high)) {
        return std::nullopt;
    }
    return static_cast<Int>(v);
}

}  // namespace seventhslide::util
