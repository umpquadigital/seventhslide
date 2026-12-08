#include "seventhslide/layout/chord_style.hpp"

#include <algorithm>

namespace seventhslide::layout {

ChordStyle clamped(ChordStyle style) noexcept
{
    style.size_pct = std::clamp(style.size_pct, k_min_chord_size_pct, k_max_chord_size_pct);
    style.gap_pct = std::clamp(style.gap_pct, 0, k_max_chord_gap_pct);
    return style;
}

}  // namespace seventhslide::layout
