#pragma once

// A song's title slides: a title token (``t1``) in the play order makes one on
// every output, as they all walk one line cursor. Each output's theme decides
// what it paints there.

#include "seventhslide/build/song_layout.hpp"

namespace seventhslide::build {

/**
 * Whether title slides hold the song's opening lines, dimmed (follow-lines +
 * ``title_slide_show_lines``). The frame leaves them out where it has title
 * text to show (``scene::build_scene_frame``).
 */
[[nodiscard]] bool should_show_title_upcoming(const theme::ResolvedTheme& theme) noexcept;

/**
 * Show the next lyric window on the title slide ``group_index``: its lines,
 * with ``active_count = 0``, or with ``active_only`` just those active there.
 * The title line stays the slide's own. With no lyric slide after it, the slide
 * is left as it is. Does not rebuild ``line_to_slide``.
 */
void show_upcoming_on_title(LayoutResult& result, std::size_t group_index, bool active_only);

}  // namespace seventhslide::build
