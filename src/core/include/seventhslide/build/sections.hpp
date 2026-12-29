#pragma once

// The sections of what a build plays, by line: a song's verse-order entries, a
// Freeform document's runs of cues, or a Bible passage's verses.

#include "seventhslide/build/slide_builder.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::build {

struct SectionStart {
    int line = 0;
    /// ``v1``, without a section letter, or a Bible verse's ``3:16``. Empty for
    /// a section with no label.
    std::string code;

    [[nodiscard]] bool operator==(const SectionStart&) const = default;
};

/// Each section's first line, in order. A chorus sung twice running is two.
/// Empty where slides are not in sections (a Freeform gallery).
[[nodiscard]] std::vector<SectionStart> section_starts(const SlideBuildResult& built);

/// Which one a move to a section goes to, where it plays more than once.
enum class Repeat {
    Ahead,  ///< the one ``line`` is in, else the next one, else the last before it
    First,  ///< the first of them all
};

/// The first line of the section ``code`` names, or with a type's letter
/// alone (``p``, a Pre-Chorus), of one of that type. None when ``built`` has no
/// such section.
[[nodiscard]] std::optional<int> find_section(const SlideBuildResult& built, std::string_view code,
                                              int line, Repeat repeat);

/// The first line of the section after the one ``line`` is in, or with a
/// negative ``direction``, before it.
[[nodiscard]] std::optional<int> adjacent_section(const SlideBuildResult& built, int line,
                                                  int direction);

}  // namespace seventhslide::build
