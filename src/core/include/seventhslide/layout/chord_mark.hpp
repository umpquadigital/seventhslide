#pragma once

// Chord markers taken out of markup, with where they stood.
// Seam: plain C++20 (no Qt).

#include <cstddef>
#include <string>
#include <vector>

namespace seventhslide::layout {

/// A chord marker taken out of markup: the chord, and the UTF-8 byte offset
/// in the markup's plain text (tags read, line breaks not counted) of the
/// character it was before. An offset at the end is a chord after the text.
struct ChordMark {
    std::size_t at = 0;
    std::string chord;

    [[nodiscard]] bool operator==(const ChordMark&) const noexcept = default;
};

/// Markup with its chord markers taken out, and the markers.
struct ChordMarks {
    std::string markup;
    std::vector<ChordMark> marks;

    [[nodiscard]] bool operator==(const ChordMarks&) const noexcept = default;
};

}  // namespace seventhslide::layout
