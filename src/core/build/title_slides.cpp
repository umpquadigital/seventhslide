#include "seventhslide/build/title_slides.hpp"

#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::build {

bool title_slide_mode_active(std::string_view verse_order) noexcept
{
    return std::ranges::any_of(util::split_ws(verse_order), [](std::string_view token) {
        return parse::is_title_code(util::to_lower(token));
    });
}

bool should_show_title_upcoming(
    bool title_mode_active,
    const theme::ResolvedTheme& theme,
    bool this_output_has_overlay) noexcept
{
    return title_mode_active && theme.behavior.follow_lines > 0
        && theme.behavior.title_slide_show_lines && !this_output_has_overlay;
}

bool show_upcoming_on_title(LayoutResult& result, std::size_t group_index, bool active_only)
{
    auto& groups = result.groups;
    for (std::size_t j = group_index + 1; j < groups.size(); ++j) {
        if (groups[j].is_title) {
            continue;
        }
        auto& title = groups[group_index];
        // Keep the title line as this slide's own before the window below it
        // is borrowed - it is what keeps the line pointing at this slide.
        if (title.owner_line < 0 && !title.indices.empty()) {
            title.owner_line = title.indices.front();
        }
        title.indices = groups[j].indices;
        const auto active = static_cast<std::size_t>(std::max(0, groups[j].active_count));
        if (active_only && active < title.indices.size()) {
            title.indices.resize(active);
        }
        title.active_count = 0;
        return true;
    }
    return false;
}

void apply_title_upcoming(LayoutResult& result)
{
    for (std::size_t i = 0; i < result.groups.size(); ++i) {
        if (result.groups[i].is_title) {
            (void)show_upcoming_on_title(result, i);
        }
    }
    result.line_to_slide = layout::build_line_to_slide(result.groups, result.lines.size());
}

void apply_title_slide_layout(
    LayoutResult& result,
    const theme::ResolvedTheme& theme,
    bool title_mode_active,
    bool this_output_has_overlay)
{
    if (should_show_title_upcoming(title_mode_active, theme, this_output_has_overlay)) {
        apply_title_upcoming(result);
    }
}

}  // namespace seventhslide::build
