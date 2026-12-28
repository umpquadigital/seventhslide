#pragma once

// The content families a theme is chosen for (songs, Bible passages, media),
// and which of them each kind of content takes its looks from.

#include "seventhslide/canvas/enum_names.hpp"
#include "seventhslide/model/content_kind.hpp"

#include <cstddef>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::theme {

using canvas::to_string;

enum class ThemeCategory {
    Song,
    Bible,
    Media,
};

inline constexpr util::Named<ThemeCategory> k_theme_category_names[] = {
    {ThemeCategory::Song, "song"},
    {ThemeCategory::Bible, "bible"},
    {ThemeCategory::Media, "media"},
};
[[nodiscard]] constexpr const auto& enum_names(ThemeCategory) noexcept
{
    return k_theme_category_names;
}

inline constexpr ThemeCategory k_theme_categories[] = {
    ThemeCategory::Song,
    ThemeCategory::Bible,
    ThemeCategory::Media,
};
inline constexpr std::size_t k_theme_category_count = std::size(k_theme_categories);
static_assert(std::size(k_theme_category_names) == k_theme_category_count);

[[nodiscard]] constexpr std::optional<ThemeCategory> theme_category_from_string(
    std::string_view name) noexcept
{
    return util::find_value(k_theme_category_names, name);
}

/// Whether the category is given a background theme. Media is not: a
/// picture, video, web page or live source fills the canvas over black, and
/// audio paints nothing.
[[nodiscard]] constexpr bool takes_background(ThemeCategory category) noexcept
{
    return category != ThemeCategory::Media;
}

/// Whose picks content of one kind uses: the category its text theme comes
/// from, and the one its background comes from. Either may be none.
struct ThemeNeeds {
    std::optional<ThemeCategory> theme;
    std::optional<ThemeCategory> bg;

    [[nodiscard]] bool operator==(const ThemeNeeds&) const noexcept = default;
};

/**
 * What ``kind`` takes its looks from.
 *
 * A divider paints only a background, the songs' (it is a heading in the
 * rundown, shown between songs). A Freeform slide carries its own design and
 * background, so it takes nothing.
 */
[[nodiscard]] constexpr ThemeNeeds theme_needs(model::ContentKind kind) noexcept
{
    switch (kind) {
    case model::ContentKind::Song:
        return {ThemeCategory::Song, ThemeCategory::Song};
    case model::ContentKind::Bible:
        return {ThemeCategory::Bible, ThemeCategory::Bible};
    case model::ContentKind::Image:
    case model::ContentKind::Video:
    case model::ContentKind::Audio:
    case model::ContentKind::Web:
    case model::ContentKind::Live:
        return {ThemeCategory::Media, std::nullopt};
    case model::ContentKind::Divider:
    case model::ContentKind::Empty:
        return {std::nullopt, ThemeCategory::Song};
    case model::ContentKind::Freeform:
        break;
    }
    return {};
}

/// The categories content of ``kind`` takes picks from (its ``theme_needs``):
/// what a map stored for such content may hold.
[[nodiscard]] inline std::vector<ThemeCategory> categories_for(model::ContentKind kind)
{
    const auto needs = theme_needs(kind);
    std::vector<ThemeCategory> out;
    if (needs.theme) {
        out.push_back(*needs.theme);
    }
    if (needs.bg && needs.bg != needs.theme) {
        out.push_back(*needs.bg);
    }
    return out;
}

}  // namespace seventhslide::theme
