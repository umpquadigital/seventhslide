#pragma once

#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::model {

// Background theme field set.
inline constexpr std::string_view k_bg_theme_keys[] = {
    "background_blanks",
    "background_color",
    "background_image",
    "background_type",
    "background_video",
    "background_video_loop_fade",
    "bg_enable_fade",
    "bg_fade_duration",
};

/**
 * Text theme field sets, one per kind of text theme.
 *
 * A text theme's design is ``elements`` (only its own design contexts). What
 * is left here is the handful of settings that are not attached to any one
 * object: packing policy, what a lost live source shows, and the content fade
 * (``transitions``, only its own contexts'). Geometry and typography live on the elements and are read from
 * ``theme::ResolvedTheme`` after resolve.
 */
inline constexpr std::string_view k_song_theme_keys[] = {
    "active_lines_only",
    "balance_wrapped_lines",
    "balance_wrapped_strength",
    "elements",
    "fluid_slides",
    "follow_lines",
    "prevent_mixed_active",
    "show_title_slides",
    "slide_breaks_from",
    "title_slide_show_lines",
    "transitions",
    "verse_gap",
};

inline constexpr std::string_view k_bible_theme_keys[] = {
    "bible_fluid_verses",
    "elements",
    "slide_breaks_from",
    "transitions",
};

inline constexpr std::string_view k_media_theme_keys[] = {
    "elements",
    "live_signal_loss",
    "transitions",
};

/// The theme priority tiers, in their default order: a slide's theme can be
/// chosen on the item or song (``content``), on the service, or as the
/// output's default for the category (``global``). A stored priority is any
/// permutation of these (see ``normalize_theme_priority``).
inline constexpr std::string_view k_default_theme_priority[] = {
    "content",
    "service",
    "global",
};

[[nodiscard]] inline bool key_in(std::string_view key,
                                 std::span<const std::string_view> keys) noexcept
{
    return std::ranges::find(keys, key) != keys.end();
}

/// ``order`` (each tier name trimmed) when it is a permutation of the theme
/// priority tiers, else the default order.
[[nodiscard]] inline std::vector<std::string> normalize_theme_priority(
    std::vector<std::string> order)
{
    for (auto& tier : order) {
        tier = util::trim(tier);
    }
    if (std::ranges::is_permutation(order, k_default_theme_priority)) {
        return order;
    }
    return {std::begin(k_default_theme_priority), std::end(k_default_theme_priority)};
}

} // namespace seventhslide::model
