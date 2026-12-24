#include "seventhslide/theme/theme_category.hpp"

#include "seventhslide/util/enum_names.hpp"

#include <iterator>

namespace seventhslide::theme {

namespace {

constexpr util::Named<ThemeCategory> k_category_names[] = {
    {ThemeCategory::Song, "song"},
    {ThemeCategory::Bible, "bible"},
    {ThemeCategory::Media, "media"},
};
static_assert(std::size(k_category_names) == k_theme_category_count);

}  // namespace

std::string_view to_string(ThemeCategory category) noexcept
{
    return util::name_of(k_category_names, category);
}

std::optional<ThemeCategory> theme_category_from_string(std::string_view name) noexcept
{
    return util::find_value(k_category_names, name);
}

}  // namespace seventhslide::theme
