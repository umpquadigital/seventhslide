#pragma once

// Title slides: upcoming-line reuse on a song's title slides.
// Plain C++20 (no Qt).

#include "seventhslide/build/song_layout.hpp"

#include <string_view>

namespace seventhslide::build {

/**
 * Whether the song has a title slide: a title token (``t1``) in its verse order.
 *
 * The song alone decides this. Every output walks one line cursor, so the
 * slide is on all of them or on none. Each output's theme then decides what it
 * paints there: its ``show_title_slides`` switches its Titles design on or off,
 * and one that shows no title text there may show the song's opening lines
 * instead (``should_show_title_upcoming``).
 */
[[nodiscard]] bool title_slide_mode_active(std::string_view verse_order) noexcept;

/**
 * Whether title slides hold the song's opening lines, dimmed (follow-lines +
 * ``title_slide_show_lines``). The frame leaves them out where it has title
 * text to show (``scene::build_scene_frame``).
 */
[[nodiscard]] bool should_show_title_upcoming(const theme::ResolvedTheme& theme) noexcept;

/**
 * Show the next lyric window on the title slide ``group_index``: its lines,
 * with ``active_count = 0``, or with ``active_only`` just those active there.
 * The title line stays the slide's own. False when no lyric slide follows.
 * Does not rebuild ``line_to_slide``.
 */
bool show_upcoming_on_title(LayoutResult& result, std::size_t group_index, bool active_only = false);

/**
 * ``show_upcoming_on_title`` for every title slide. Rebuilds the map.
 */
void apply_title_upcoming(LayoutResult& result);

/**
 * Apply title-slide layout policy for one output after ``compute_song_layout``
 * (with ``suppress_titles == title_mode_active``): ``apply_title_upcoming``
 * on the title slides when this output shows upcoming lines on them.
 */
void apply_title_slide_layout(
    LayoutResult& result,
    const theme::ResolvedTheme& theme,
    bool title_mode_active);

}  // namespace seventhslide::build
