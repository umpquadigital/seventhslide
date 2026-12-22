#pragma once

// A frame rate as the exact fraction video tools and receivers know it by.

#include <cmath>
#include <initializer_list>
#include <numeric>

namespace seventhslide::util {

/// ``num / den`` pictures a second, in lowest terms.
struct FrameRatio {
    int num = 30;
    int den = 1;

    [[nodiscard]] constexpr double rate() const noexcept { return double(num) / double(den); }
    friend constexpr bool operator==(const FrameRatio&, const FrameRatio&) = default;
};

/// ``rate`` (above 0, up to a few hundred), to three places. One written as
/// NTSC video's is, 23.98 or 23.976, 29.97, 47.95, 59.94 or 119.88, is that
/// rate exactly: 24, 30, 48, 60 or 120 slowed by 1000/1001.
[[nodiscard]] inline FrameRatio frame_ratio(double rate)
{
    for (const int whole : {24, 30, 48, 60, 120}) {
        const FrameRatio ntsc{whole * 1000, 1001};
        if (std::abs(rate - ntsc.rate()) < 0.007) {
            const int common = std::gcd(ntsc.num, ntsc.den);
            return {ntsc.num / common, ntsc.den / common};
        }
    }
    const int thousandths = static_cast<int>(std::lround(rate * 1000.0));
    const int common = std::gcd(thousandths, 1000);
    return {thousandths / common, 1000 / common};
}

}  // namespace seventhslide::util
