#pragma once

// Chord marks in lyrics: ``[G]`` before the syllable the chord is played on.
// Seam: plain C++20 (no Qt).

#include <cstddef>
#include <optional>
#include <string_view>

namespace seventhslide::music {

/// Where a chord mark is: its ``[`` and its ``]``.
struct ChordMarkAt {
    std::size_t open = 0;
    std::size_t close = 0;
};

/// The first chord mark in ``text`` at or after ``from``: the first ``[``
/// there, and the first ``]`` after it. The text between may hold another
/// ``[``. Nullopt when there is none, and then there is none further on.
[[nodiscard]] inline std::optional<ChordMarkAt> next_chord_mark(std::string_view text,
                                                               std::size_t from) noexcept
{
    const auto open = text.find('[', from);
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    const auto close = text.find(']', open + 1);
    if (close == std::string_view::npos) {
        return std::nullopt;
    }
    return ChordMarkAt{open, close};
}

/// ``text`` read as words and chord marks, in order: ``on_text`` with each
/// run of words between marks (never empty), and ``on_mark`` with what each
/// mark holds between its brackets. A ``[`` with no ``]`` after it is a word
/// character, so only the last run can hold one. Each search starts past the
/// mark before it, and the scan ends at the first that finds none, so ``text``
/// is read once.
template <class OnText, class OnMark>
void for_each_chord_mark(std::string_view text, OnText&& on_text, OnMark&& on_mark)
{
    std::size_t at = 0;
    while (const auto mark = next_chord_mark(text, at)) {
        if (mark->open > at) {
            on_text(text.substr(at, mark->open - at));
        }
        on_mark(text.substr(mark->open + 1, mark->close - mark->open - 1));
        at = mark->close + 1;
    }
    if (at < text.size()) {
        on_text(text.substr(at));
    }
}

}  // namespace seventhslide::music
