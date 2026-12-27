#pragma once

// Layout steps the tests drive on their own, measurers of one unit a
// character, and what a painted line holds.

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/util/strings.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// One unit per character (plain words).
[[nodiscard]] inline double len_measure(std::string_view s)
{
    return static_cast<double>(s.size());
}

/// One unit per character of each run, as the golden files are measured (tags
/// take no width).
[[nodiscard]] inline double run_len(std::string_view s, const model::TextStyle& /*style*/)
{
    return len_measure(s);
}

/// ``layout::split_word_runs_to_fit`` for one marked-up line, as song layout
/// runs it: each piece is balanced markup keeping its styles, and a line that
/// fits comes back unchanged.
[[nodiscard]] inline std::vector<std::string> split_marked_line_to_fit(
    std::string_view markup,
    const layout::RunMeasurer& measure,
    int line_height_px,
    double max_width_px,
    double max_height_px)
{
    const auto words = layout::StyledWords::marked(markup);
    const int max_rows = std::max(1, static_cast<int>(max_height_px / line_height_px));
    const auto runs = layout::split_word_runs_to_fit(
        words, {0, words.size()}, [&](layout::WrapRun run) {
            const auto rows = layout::wrap_word_runs(words, run.start, run.end, measure, max_width_px);
            return static_cast<int>(rows.size()) <= max_rows;
        });
    if (runs.size() <= 1) {
        return {std::string(markup)};
    }
    std::vector<std::string> pieces;
    for (const auto& run : runs) {
        pieces.push_back(words.text(run));
    }
    return pieces;
}

/// The chords of ``line`` in order, accidentals as written.
[[nodiscard]] inline std::vector<std::string> chord_names(const layout::ChordLine& line)
{
    std::vector<std::string> out;
    for (const auto& item : line.items) {
        if (item.kind == layout::ChordItemKind::Cell && item.cell.chord && !item.cell.chord->empty()) {
            out.push_back(*item.cell.chord);
        }
    }
    return out;
}

/// ``chord_names`` of each of ``lines``, laid out or painted, one after the
/// other.
template <class Lines>
[[nodiscard]] std::vector<std::string> chord_names_of(const Lines& lines)
{
    std::vector<std::string> out;
    for (const auto& line : lines) {
        for (auto& name : chord_names(line.chords)) {
            out.push_back(std::move(name));
        }
    }
    return out;
}

/// ``text`` with its whitespace gone: rows compared by the words on them.
[[nodiscard]] inline std::string words_only(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        if (!util::is_space(c)) {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace seventhslide::test
