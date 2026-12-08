#pragma once

// Verse references within a book: ``chapter:verse``, read and written.
// Seam: plain C++20 (no Qt).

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

/// A leading ``chapter:verse`` on ``text``: the reference, and the text after the
/// one space that ends it, if any. Nullopt when ``text`` does not start with a
/// reference that is a word of its own.
struct LeadingVerseRef {
    VerseRef ref;
    std::string_view rest;
};
[[nodiscard]] std::optional<LeadingVerseRef> split_leading_verse_ref(std::string_view text);

}  // namespace seventhslide::parse
