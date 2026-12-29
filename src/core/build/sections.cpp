#include "seventhslide/build/sections.hpp"

#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace seventhslide::build {
namespace {

/// The last of ``starts`` at or before ``line``, or the first of them.
[[nodiscard]] auto section_at(const std::vector<SectionStart>& starts, int line)
{
    const auto after = std::ranges::upper_bound(starts, line, {}, &SectionStart::line);
    return after == starts.begin() ? after : std::prev(after);
}

}  // namespace

std::vector<SectionStart> section_starts(const SlideBuildResult& built)
{
    std::vector<SectionStart> starts;
    if (built.kind == BuildKind::Bible) {
        // A long verse's lines share its label.
        const auto& labels = built.player.all_line_labels;
        for (std::size_t line = 0; line < labels.size(); ++line) {
            if (line == 0 || labels[line] != labels[line - 1]) {
                starts.push_back({.line = static_cast<int>(line), .code = labels[line]});
            }
        }
        return starts;
    }
    // Alike on every output that has them: a Freeform item has none on an
    // output it has no deck for.
    const auto rt = std::ranges::find_if_not(
        built.outputs, [](const OutputRuntime& output) { return output.verse_indices.empty(); });
    if (rt == built.outputs.end()) {
        return starts;
    }
    const auto& sections = rt->verse_indices;
    const auto code_at = [&](std::size_t line) {
        const auto* code = util::at(rt->verse_codes, sections[line]);
        return code != nullptr ? std::string_view(*code) : std::string_view();
    };
    for (std::size_t line = 0; line < sections.size(); ++line) {
        // A verse's lettered sections (v1a, v1b) are one verse, as the layout
        // keeps them.
        if (line == 0
            || (sections[line] != sections[line - 1]
                && !parse::same_verse_sections(code_at(line - 1), code_at(line)))) {
            starts.push_back({.line = static_cast<int>(line),
                              .code = parse::base_verse_code(code_at(line))});
        }
    }
    return starts;
}

std::optional<int> find_section(const SlideBuildResult& built, std::string_view code, int line,
                                Repeat repeat)
{
    if (code.empty()) {
        return std::nullopt;
    }
    const auto starts = section_starts(built);
    const auto named = [code](const SectionStart& start) {
        return start.code == code
               || (code.size() == 1 && start.code.starts_with(code)
                   && util::all_digits(std::string_view(start.code).substr(1)));
    };
    const auto from = repeat == Repeat::First ? starts.begin() : section_at(starts, line);
    if (const auto ahead = std::find_if(from, starts.end(), named); ahead != starts.end()) {
        return ahead->line;
    }
    const auto behind = std::find_if(std::make_reverse_iterator(from), starts.rend(), named);
    return behind != starts.rend() ? std::optional(behind->line) : std::nullopt;
}

std::optional<int> adjacent_section(const SlideBuildResult& built, int line, int direction)
{
    const auto starts = section_starts(built);
    const auto here = section_at(starts, line);
    if (direction < 0) {
        return here != starts.begin() ? std::optional(std::prev(here)->line) : std::nullopt;
    }
    return here != starts.end() && std::next(here) != starts.end()
               ? std::optional(std::next(here)->line)
               : std::nullopt;
}

}  // namespace seventhslide::build
