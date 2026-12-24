#pragma once

// Bible chunking - shared verse chunks -> per-output slides.
// Seam: plain C++20 (no Qt). Measure via ITextMeasurer.

#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/theme/resolved_theme.hpp"

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::build {

/// One verse to lay out.
using BibleVerseInput = model::PassageVerse;

/// Shared chunks for one verse (text includes ``{chapter}:{verse} `` prefix).
struct BibleVerseChunks {
    int verse_num = 0;
    std::vector<std::string> chunks;
};

/// Unified chunk plan across all verses (player ``plain_lines`` / labels).
struct BibleChunkPlan {
    int chapter = 0;
    std::vector<BibleVerseChunks> verses;
    std::vector<std::string> plain_lines;
    std::vector<std::string> line_labels;  // ``"{chapter}:{verse}"``
};

/// One audience bible slide for a single output.
struct BibleSlide {
    /// Display text; verses sharing a slide are joined by a space. Shown
    /// citations keep the layout marker ``"ch:v "`` so paint wraps where the fit
    /// pass did. Hidden citations are stripped.
    std::string text;
    /// ``"ch:v"`` of each citation marker in ``text``, in order. Empty when
    /// citations are hidden.
    std::vector<std::string> citations;
};

struct BibleOutputSlides {
    std::vector<BibleSlide> slides;
    /// Flat chunk index -> slide index (same length as ``BibleChunkPlan::plain_lines``).
    std::vector<int> line_to_slide;
};

/// How ``theme`` paints a verse number (``ch:v``) in its Bible text: its size,
/// font, color, rise, and the gap that stands for the space after it.
[[nodiscard]] model::TextStyle bible_citation_look(const theme::ResolvedTheme& theme);

/// One citation marker found in bible body text.
struct BibleCitationMarker {
    /// Byte offset of ``ch:v`` in the searched text.
    std::size_t offset = 0;
    /// Byte length of ``ch:v`` (excludes the trailing space).
    std::size_t length = 0;
    /// A layout space follows the marker (paint drops it for the citation margin).
    bool trailing_space = false;

    /// One past the marker, including its trailing space.
    [[nodiscard]] std::size_t end() const noexcept
    {
        return offset + length + (trailing_space ? 1 : 0);
    }
};

/**
 * Citation markers in ``text``: whole space-delimited words equal to one of
 * ``citations``.
 *
 * Markers are matched against the slide's known citations, never by shape, so
 * verse text that happens to contain ``digits:digits`` is left alone.
 */
[[nodiscard]] std::vector<BibleCitationMarker> find_bible_citation_markers(
    std::string_view text,
    const std::vector<std::string>& citations);

/**
 * Width measurer for bible body text carrying citation markers.
 *
 * Measures what paint draws: the text at ``box_style``, every marker of
 * ``citations`` in it in ``citation_look``, with no space after it. The fit pass
 * and the scene builder both wrap through this, so they break rows at the same
 * words. A citation counts as no more than ``max_width_px``, so that wrapping
 * never cuts it. Only ``measurer`` must outlive the result.
 */
[[nodiscard]] layout::WidthMeasurer bible_text_measurer(
    const layout::FontStyle& box_style,
    const model::TextStyle& citation_look,
    const std::vector<std::string>& citations,
    layout::ITextMeasurer& measurer,
    double max_width_px = std::numeric_limits<double>::infinity());

/**
 * Split one verse into chunks that fit *every* bible output's box.
 *
 * Chunks are shared across outputs (player line indices are global), so each
 * output's box constrains the split in turn. Empty ``bible_themes`` -> single
 * prefixed chunk.
 */
[[nodiscard]] std::vector<std::string> chunk_bible_verse(
    int chapter,
    int verse_num,
    std::string_view verse_text,
    const std::vector<const theme::ResolvedTheme*>& bible_themes,
    layout::ITextMeasurer& measurer);

/**
 * Chunk all verses and build flat ``plain_lines`` / ``line_labels``
 * (shared across outputs).
 */
[[nodiscard]] BibleChunkPlan plan_bible_chunks(
    int chapter,
    const std::vector<BibleVerseInput>& verses,
    const std::vector<const theme::ResolvedTheme*>& bible_themes,
    layout::ITextMeasurer& measurer);

/**
 * Pack shared chunks into slides for one output.
 *
 * Chunks of one verse fill a slide greedily. With ``bible_fluid_verses`` the next
 * verse joins the open slide when the whole verse fits; a verse is never split
 * to use leftover room. Otherwise every verse starts a new slide.
 */
[[nodiscard]] BibleOutputSlides build_bible_slides_for_output(
    const theme::ResolvedTheme& theme,
    const BibleChunkPlan& plan,
    layout::ITextMeasurer& measurer);

/**
 * The slides of an output that shows another's (``line_to_slide``, flat chunk
 * index -> slide, of ``slide_count`` slides): each holds the chunks that one
 * puts on it, joined by a space, as ``build_bible_slides_for_output`` joins
 * them, its citations shown or hidden as ``citations_shown`` says. Its
 * ``line_to_slide`` is the one given. A slide it shows nothing of is empty.
 */
[[nodiscard]] BibleOutputSlides bible_slides_following(const BibleChunkPlan& plan,
                                                       const std::vector<int>& line_to_slide,
                                                       int slide_count,
                                                       bool citations_shown);

/**
 * What an Upcoming box shows on slide ``slide_index`` of an output that packed
 * ``plan`` as ``line_to_slide`` says: a line per verse, or per line of a verse
 * set out in lines. ``NextSlide`` is the verses on the next slide;
 * ``NextLines`` the ``count`` verses after this slide's, the rest of a verse
 * this slide cuts counted as one. A whole verse starts with its ``"ch:v "``
 * when ``citations_shown``. None after the last slide.
 */
[[nodiscard]] std::vector<std::string> bible_upcoming_lines(const BibleChunkPlan& plan,
                                                            const std::vector<int>& line_to_slide,
                                                            int slide_index,
                                                            theme::UpcomingShows shows,
                                                            int count,
                                                            bool citations_shown);

}  // namespace seventhslide::build
