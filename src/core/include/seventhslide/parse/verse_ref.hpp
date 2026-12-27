#pragma once

// Verse references within a book: ``chapter:verse``, read and written.

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// One verse by chapter and number, as a Bible line labels it (``3:16``).
struct VerseRef {
    int chapter = 0;
    int verse = 0;

    [[nodiscard]] bool operator==(const VerseRef&) const noexcept = default;
};

/// The longest chapter (Psalms) and the longest one's last verse (Psalm 119).
inline constexpr int k_max_bible_chapter = 150;
inline constexpr int k_max_bible_verse = 176;

/// ``chapter:verse``.
[[nodiscard]] std::string format_verse_ref(VerseRef ref);

/// ``text`` when it is exactly ``chapter:verse`` with both in range, else nullopt.
[[nodiscard]] std::optional<VerseRef> parse_verse_ref(std::string_view text);

}  // namespace seventhslide::parse
