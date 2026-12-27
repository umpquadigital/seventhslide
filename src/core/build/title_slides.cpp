#include "seventhslide/build/title_slides.hpp"

namespace seventhslide::build {

bool should_show_title_upcoming(const theme::ResolvedTheme& theme) noexcept
{
    return theme.behavior.follow_lines > 0 && theme.behavior.title_slide_show_lines;
}

void show_upcoming_on_title(LayoutResult& result, std::size_t group_index, bool active_only)
{
    auto& groups = result.groups;
    for (std::size_t j = group_index + 1; j < groups.size(); ++j) {
        if (groups[j].is_title) {
            continue;
        }
        auto& title = groups[group_index];
        title.indices = groups[j].indices;
        if (active_only) {
            title.indices.resize(static_cast<std::size_t>(groups[j].active_count));
        }
        title.active_count = 0;
        return;
    }
}

}  // namespace seventhslide::build
