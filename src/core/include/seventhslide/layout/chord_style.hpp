#pragma once

// How a lyrics box draws chords: size, gap and colour.
// Seam: plain C++20 (no Qt).

#include <string>
#include <string_view>

namespace seventhslide::layout {

inline constexpr int k_default_chord_size_pct = 75;
inline constexpr int k_min_chord_size_pct = 25;
inline constexpr int k_max_chord_size_pct = 200;
inline constexpr int k_default_chord_gap_pct = 15;
inline constexpr int k_max_chord_gap_pct = 100;
inline constexpr std::string_view k_default_chord_color = "#ffd400";

/// How a lyrics box draws chords: a theme's Lyrics element sets it. Sizes are
/// percents of the lyric size, so they hold at any canvas size.
struct ChordStyle {
    /// Chord glyph size.
    int size_pct = k_default_chord_size_pct;
    /// Room from the chords' baseline to the top of the capitals under them.
    int gap_pct = k_default_chord_gap_pct;
    std::string color{k_default_chord_color};

    [[nodiscard]] bool operator==(const ChordStyle&) const noexcept = default;
};

/// ``style`` with its percents in range.
[[nodiscard]] ChordStyle clamped(ChordStyle style) noexcept;

}  // namespace seventhslide::layout
