#include "seventhslide/build/even_wrap.hpp"

#include <algorithm>

namespace seventhslide::build {

namespace {

/// The rows ``words`` take at ``width``: at least one, for a line without words.
[[nodiscard]] int rows_at(const layout::StyledWords& words, const layout::RunMeasurer& measure, double width)
{
    const auto rows = layout::wrap_word_runs(words, 0, words.size(), measure, width);
    return std::max(1, static_cast<int>(rows.size()));
}

/// The least width in ``[lo, hi]``, to half a pixel, that ``fits``, for a
/// ``fits`` that holds at ``hi`` and keeps holding as the width grows.
template <class Fits>
[[nodiscard]] double bisect_min_width(double lo, double hi, Fits fits)
{
    while (hi - lo > 0.5) {
        const double mid = (lo + hi) / 2.0;
        if (fits(mid)) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return hi;
}

}  // namespace

double min_even_width(const layout::StyledWords& words, const layout::RunMeasurer& measure, double box_w)
{
    const int n = rows_at(words, measure, box_w);
    if (n <= 1) {
        return box_w;
    }
    // Widest-word floor.
    double lo = 0.0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        lo = std::max(lo, words.width(i, i + 1, measure));
    }
    return bisect_min_width(lo, box_w, [&](double width) { return rows_at(words, measure, width) <= n; });
}

double topheavy_even_width(const layout::StyledWords& words, const layout::RunMeasurer& measure, double box_w)
{
    const int n = rows_at(words, measure, box_w);
    if (n <= 1) {
        return box_w;
    }
    for (std::size_t i = 1; i < words.size(); ++i) {
        const double target = words.width(0, i, measure);
        if (target > box_w) {
            break;
        }
        const auto runs = layout::wrap_word_runs(words, 0, words.size(), measure, target);
        if (static_cast<int>(runs.size()) != n) {
            continue;
        }
        const auto wider_below = std::ranges::adjacent_find(
            runs, [](double above, double below) { return below > above + 0.5; },
            [&](const layout::WrapRun& run) { return words.width(run.start, run.end, measure); });
        if (wider_below == runs.end()) {
            return target;
        }
    }
    return min_even_width(words, measure, box_w);
}

double search_even_target(
    double ideal,
    double box_w,
    double cap,
    const std::function<double(double)>& slide_height)
{
    if (slide_height(ideal) <= cap) {
        return ideal;
    }
    return bisect_min_width(ideal, box_w, [&](double width) { return slide_height(width) <= cap; });
}

void even_one_slide(
    const std::vector<int>& indices,
    std::vector<LayoutLine>& lines,
    const layout::RunMeasurer& measure,
    double box_w,
    double cap,
    double strength)
{
    // Each line on the slide is tokenised once; the target search below wraps
    // them all at every step it tries.
    struct SlideLine {
        LayoutLine* line;
        layout::StyledWords words;
    };
    std::vector<SlideLine> slide;
    slide.reserve(indices.size());
    for (const int i : indices) {
        auto& ln = lines[static_cast<std::size_t>(i)];
        slide.push_back({&ln, layout::StyledWords::marked(ln.text)});
    }

    const SlideLine* widest = nullptr;
    double widest_w = -1.0;
    for (const auto& entry : slide) {
        if (!entry.line->evenable) {
            continue;
        }
        const double w = entry.words.width(0, entry.words.size(), measure);
        if (w > widest_w) {
            widest_w = w;
            widest = &entry;
        }
    }
    if (widest == nullptr) {
        return;
    }

    const double ideal = topheavy_even_width(widest->words, measure, box_w);
    if (ideal >= box_w) {
        return;
    }

    auto slide_height = [&](double target) -> double {
        double total = 0.0;
        for (const auto& entry : slide) {
            // A line evening leaves alone keeps the height layout gave it
            // (a chord line's rows are its chords', not its words').
            if (!entry.line->evenable) {
                total += static_cast<double>(entry.line->base_height_px);
                continue;
            }
            const int n = rows_at(entry.words, measure, target);
            total += static_cast<double>(n) * static_cast<double>(entry.line->line_height_px)
                + static_cast<double>(entry.line->extra_px);
        }
        return total;
    };

    double target = search_even_target(ideal, box_w, cap, slide_height);
    target = box_w - strength * (box_w - target);
    if (target >= box_w - 0.5) {
        return;
    }

    for (auto& entry : slide) {
        if (!entry.line->evenable) {
            continue;
        }
        const auto runs = layout::wrap_word_runs(entry.words, 0, entry.words.size(), measure, target);
        // Store fragments when the wrap baked breaks; a single row stays empty
        // so paint uses the box wrap.
        entry.line->wrap_fragments.clear();
        entry.line->evened = runs.size() > 1;
        if (runs.size() > 1) {
            for (const auto& run : runs) {
                entry.line->wrap_fragments.push_back(entry.words.text(run));
            }
        }
    }
}

void apply_even_wrap_if_enabled(
    LayoutResult& result,
    const theme::ResolvedTheme& theme,
    const layout::RunMeasurer& measure,
    double box_w,
    double cap)
{
    const double strength = theme.behavior.balance_wrapped_strength / 100.0;
    if (!theme.behavior.balance_wrapped_lines || strength <= 0.0
        || theme.behavior.follow_lines > 0) {
        return;
    }
    for (const auto& group : result.groups) {
        even_one_slide(group.indices, result.lines, measure, box_w, cap, strength);
    }
}

}  // namespace seventhslide::build
