#pragma once

// Song slide layout: verses -> measured lines -> slide groups.
// Seam: plain C++20; uses parse / wrap / chords / ITextMeasurer (no Qt).

#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/slide_grouper.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/music/transpose.hpp"
#include "seventhslide/theme/resolved_theme.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::build {

/// One finished logical line ready for packing / later paint.
struct LayoutLine {
    std::string text;  // plain lyric (empty for virtual title); may carry ``<b>/<i>/<u>``
    std::string label;
    int verse_index = 0;
    int base_height_px = 0;
    int active_height_px = 0;
    /// Effective height per visual line (evening / paint); excludes ``extra_px``.
    int line_height_px = 0;
    int extra_px = 0;
    bool evenable = false;
    bool is_title = false;
    /// ``text`` with its chords as they sound, when it has some (a part of a
    /// split line, its own words' chords): kept whether or not this output
    /// shows chords, and as they sound though it shows capo shapes, as the
    /// line list and Save as Freeform read it whichever output a row's line
    /// is taken from.
    std::string chord_text;
    /// Present when ``show_chords`` and the source line had markers: the
    /// chords over ``text``. Paint wraps them to the box
    /// (``layout::wrap_chord_items``); the heights above count those rows.
    layout::ChordLine chords;
    bool has_chord_layout = false;
    /// Baked visual fragments for paint when the logical line needs more than one
    /// visual line (even-wrap target and/or full box width), a word wider than
    /// the box cut across them. Empty => single visual line (or chord/title -
    /// paint uses ``text`` as-is).
    std::vector<std::string> wrap_fragments;
    /// ``wrap_fragments`` are evening's breaks, not what the box's width makes.
    bool evened = false;
};

/// The height ``line`` paints at in ``theme``'s box at the box's own size: what
/// a follow line from another theme chip takes on this one's slide.
[[nodiscard]] int painted_line_height_px(const LayoutLine& line,
                                         const theme::ResolvedTheme& theme,
                                         layout::ITextMeasurer& measurer);

struct LayoutResult {
    std::vector<LayoutLine> lines;
    std::vector<layout::SlideGroup> groups;
    std::vector<std::string> verse_codes;
    std::vector<int> line_to_slide;
    /// The rows every output laid out together shares (see
    /// ``compute_song_layouts``) - what the player's cursor steps through -
    /// each mapped to the line in ``lines`` that shows it, or -1 where this
    /// output shows nothing for it. A line shown whole where others show it in
    /// parts covers each part's row.
    std::vector<int> row_lines;
};

/// ``layout.line_to_slide`` per row. A row the output shows nothing for keeps
/// the slide of the row before it (the first slide before any).
[[nodiscard]] std::vector<int> row_to_slide(const LayoutResult& layout);

/// How a song's chords are shown: as it sounds (``layout::song_transposition``)
/// and, on an output whose theme shows capo shapes, as the shapes played with
/// its capo (``layout::capo_shapes_transposition``). With no capo they are
/// the same.
struct SongChords {
    music::Transposition sounding;
    music::Transposition capo_shapes;
};

/**
 * Lay a song out on several outputs at once, one result per output in order.
 *
 * The player has one cursor for all outputs, so every output gets the same
 * rows; each still groups them into slides its own way (four lines a slide on
 * one, two on another). A line too tall for some output's box, at any size that
 * output draws it at, is split into parts that fit every output that cannot
 * show it whole; an output with room shows it whole and holds it across the
 * parts' rows. Each line is read and tokenised once for each way the outputs
 * show its chords.
 *
 * Applies ``balance_wrapped_lines`` when enabled. Theme title prepend remains a
 * separate post-pass. Virtual ``t1`` from ``suppress_titles`` is included.
 * ``measurer`` supplies advance widths; line-height uses ``css_line_height_px``.
 *
 * Every chord in ``lyrics`` is moved as ``chords`` says before any line is
 * measured - as it sounds, or as capo shapes on an output whose Lyrics box
 * shows those (``theme::ChordShapes``) - so a line's chord rows, its wrapping
 * and its slide are those of the chords it shows. They are moved in the order
 * they are written, so a change of key (``[=D]``) holds for the chords written
 * after it wherever they are played; no slide shows the change itself, and a
 * line with nothing else takes no row. ``lyrics`` itself, the chords as
 * written, is left as it is.
 *
 * ``leads`` gives, per output, the index of the output whose slide breaks it
 * shows, or -1 where it breaks its own; missing entries are -1, and so is one naming itself or an
 * output that does not break its own. Such an output splits nothing and adds
 * no row: it shows a line in parts where its lead does, each line on the
 * slide its lead shows on the line's first row, so it has as many slides as
 * its lead, a slide it shows nothing on empty. A line only it would show
 * (chords alone) it does not show.
 */
[[nodiscard]] std::vector<LayoutResult> compute_song_layouts(
    const std::vector<const theme::ResolvedTheme*>& themes,
    layout::ITextMeasurer& measurer,
    std::string_view lyrics,
    std::string_view verse_order = {},
    bool suppress_titles = false,
    const SongChords& chords = {},
    const std::vector<int>& leads = {});

/// ``compute_song_layouts`` for one output.
[[nodiscard]] LayoutResult compute_song_layout(
    const theme::ResolvedTheme& theme,
    layout::ITextMeasurer& measurer,
    std::string_view lyrics,
    std::string_view verse_order = {},
    bool suppress_titles = false,
    const SongChords& chords = {});

/**
 * What an Upcoming box shows on slide ``slide_index`` of ``layout``: each line
 * as lyric markup (no chords; ``<b>/<i>/<u>`` kept).
 *
 * A slide's own lines are those it shows as current: a title slide's, its
 * title alone, whatever lyrics it borrows to show below. ``NextSlide`` is the
 * own lines of the next slide that is no title; ``NextLines`` the ``count``
 * lines after this slide's own, whatever slide or section they are on, title
 * lines passed over; a slide with no own lines goes on from the last slide
 * before it that has some. A line the box would show blank (chords alone
 * where they are shown) is passed over and not counted, and a line laid out
 * in parts counts each part. None after the last.
 */
[[nodiscard]] std::vector<std::string> upcoming_lines(const LayoutResult& layout,
                                                      int slide_index,
                                                      theme::UpcomingShows shows,
                                                      int count);

/**
 * True when ``line_index`` follows ``prev_line_index`` across a verse boundary
 * that fluid slides separate with the theme's ``verse_gap``. Sections of one
 * lettered verse (``v1a`` / ``v1b``) are not separated.
 */
[[nodiscard]] bool needs_verse_gap(const LayoutResult& layout,
                                   bool fluid_slides,
                                   int verse_gap,
                                   int line_index,
                                   int prev_line_index);

}  // namespace seventhslide::build
