#pragma once

// What a section of the play order (a song's verse, a passage's verse) is
// called, and the tokens that name the current and the next one in a text box.
// Seam: plain C++20 (no Qt).

#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// How a section's code (``v1``, ``3:16``) is written out.
enum class SectionLabel {
    Code,    ///< ``V1``; a Bible verse's ``3:16``
    Name,    ///< ``Verse 1``; a title's ``Title``
    Type,    ///< ``Verse``
    Letter,  ///< ``V``
    Number,  ///< ``1``; none for a title
};

/// Its stored name; an unknown name reads as ``Code``.
[[nodiscard]] std::string_view to_string(SectionLabel label) noexcept;
[[nodiscard]] SectionLabel section_label_from_string(std::string_view s) noexcept;

/// ``code`` written as ``label``. A lettered part (``v1a``) is its verse, and
/// a Bible verse is a Verse with its own number. A code that names no verse
/// type (``misc``) has only its ``Code``: the rest are empty.
[[nodiscard]] std::string section_label(std::string_view code, SectionLabel label);

/// The first section after ``after`` that has a label, or -1. ``after`` -1
/// starts at the first.
[[nodiscard]] int next_labelled_section(std::span<const std::string> codes, int after);

/// One token a text box can name a section by.
struct SectionToken {
    std::string_view name;
    bool next = false;  ///< the section after the current one
    SectionLabel label = SectionLabel::Name;
};

/// Every section token. Text boxes in themes and Freeform items fill them as
/// the item plays, and the Freeform editor keeps new fields off these names.
inline constexpr std::array<SectionToken, 8> k_section_tokens{{
    {"current-verse", false, SectionLabel::Name},
    {"current-verse-num", false, SectionLabel::Number},
    {"current-verse-type", false, SectionLabel::Type},
    {"current-verse-type-s", false, SectionLabel::Letter},
    {"next-verse", true, SectionLabel::Name},
    {"next-verse-num", true, SectionLabel::Number},
    {"next-verse-type", true, SectionLabel::Type},
    {"next-verse-type-s", true, SectionLabel::Letter},
}};

[[nodiscard]] bool is_section_token(std::string_view name) noexcept;

/// Every section token's value where ``current`` and ``next`` are the codes of
/// the two sections; an empty code leaves its tokens empty.
[[nodiscard]] std::map<std::string, std::string> section_token_values(std::string_view current,
                                                                      std::string_view next);

/// As above, for two indices into ``codes``; -1 for none.
[[nodiscard]] std::map<std::string, std::string> section_token_values(
    std::span<const std::string> codes, int current, int next);

}  // namespace seventhslide::parse
