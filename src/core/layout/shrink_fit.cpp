#include "seventhslide/layout/shrink_fit.hpp"

#include <algorithm>
#include <cmath>

namespace seventhslide::layout {

int scaled_font_size(int font_size, double scale) noexcept
{
    return std::max(1, static_cast<int>(std::lround(font_size * scale)));
}

std::vector<double> shrink_scales(int font_size)
{
    constexpr double k_step = 0.95;
    constexpr int k_smallest = 8;
    std::vector<double> scales;
    double scale = 1.0;
    for (int size = font_size; size > k_smallest;) {
        scale *= k_step;
        const int smaller = scaled_font_size(font_size, scale);
        if (smaller != size) {
            size = smaller;
            scales.push_back(scale);
        }
    }
    return scales;
}

}  // namespace seventhslide::layout
