#pragma once

// Song lyrics for the tests that need a number of slides, whatever they say.

#include <string>
#include <string_view>

namespace seventhslide::test {

/// The lyrics of a verse, v1, of ``slides`` slides of one line each:
/// ``words`` and the slide's number.
[[nodiscard]] inline std::string numbered_verse(int slides, std::string_view words = "Line ")
{
    std::string lyrics = "---[Verse:1]---\n";
    for (int i = 1; i <= slides; ++i) {
        lyrics += std::string(words) + std::to_string(i) + "\n[---][---]\n";
    }
    return lyrics;
}

}  // namespace seventhslide::test
