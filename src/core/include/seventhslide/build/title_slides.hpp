#pragma once

// Title slides: virtual title prepend and upcoming-line reuse.
// Overlay content is built in layout/overlays.hpp; this only assigns slots.
// Plain C++20 (no Qt).

#include "seventhslide/build/song_layout.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::build {

/**
 * Whether the song has a title slide: an empty verse_order (an implicit
 * title) or one with a ``t1`` token.
 *
 * The song alone decides this. Every output walks one line cursor, so the
 * slide is on all of them or on none. Each output's theme then decides what it
 * paints there: its ``show_title_slides`` switches its Titles design on or off
 * (``title_overlay_for`` in slide_builder.cpp), and an output with no title design
 * shows the song's opening lines instead (``should_show_title_upcoming``).
 */
[[nodiscard]] bool title_slide_mode_active(std::string_view verse_order) noexcept;

/// Prepend only when title mode is on and verse_order is blank.
[[nodiscard]] bool should_prepend_title_line(
    bool title_mode_active,
    std::string_view verse_order) noexcept;

/**
 * Show opening lyric lines dimmed on the title slide when this output has no
 * overlay of its own (follow-lines + ``title_slide_show_lines``).
 */
[[nodiscard]] bool should_show_title_upcoming(
    bool title_mode_active,
    const theme::ResolvedTheme& theme,
    bool this_output_has_overlay) noexcept;

/**
 * Prepend a virtual title line + group.
 * Mutates ``result`` in place; rebuilds ``line_to_slide``.
 */
void prepend_title_line(LayoutResult& result, bool show_upcoming_lines);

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
 * (with ``suppress_titles == title_mode_active``).
 *
 * - empty ``verse_order`` -> ``prepend_title_line`` (upcoming if applicable)
 * - else if upcoming -> ``apply_title_upcoming`` on existing ``t1`` groups
 */
void apply_title_slide_layout(
    LayoutResult& result,
    const theme::ResolvedTheme& theme,
    std::string_view verse_order,
    bool title_mode_active,
    bool this_output_has_overlay);

}  // namespace seventhslide::build
