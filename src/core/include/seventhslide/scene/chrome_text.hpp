#pragma once

// Copyright / verse-indicator / wall-clock string helpers.
// Seam: plain C++20 (no Qt). Scene builder + painters consume these.

#include "seventhslide/build/slide_builder.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <span>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::scene {

struct IndicatorItem {
    std::string label;  ///< as its indicator writes it: ``V1``, ``Verse 1``, ``2/4``
    bool active = false;
};

/// Colour of the indicator labels that are not the current section.
inline constexpr std::string_view k_indicator_inactive_color = "#808080";

/// The indicator's one line: every label, the current one bold, the others in
/// ``k_indicator_inactive_color``, ``gap`` spaces apart (``Object::indicator_gap``).
/// Empty when there are no items.
[[nodiscard]] model::RichLine indicator_line(
    const std::vector<IndicatorItem>& items,
    double gap = freeform::k_default_indicator_gap);

/// Built-in Bible reference tokens. ``ref`` is an alias for ``reference``.
inline constexpr std::string_view k_bible_ref_variables[] = {
    "book",
    "chapter",
    "ref",
    "reference",
    "verse-end",
    "verse-start",
    "verses",
    "version",
};

/// Built-in overlay tokens for copyright (``authors``, ``copyright``,
/// ``ccli-number``, ``ccli-license``, ...). Always contains every
/// ``k_template_variables`` key so unknown braces stay literal and known
/// empties substitute to nothing.
[[nodiscard]] std::map<std::string, std::string> copyright_token_values(
    const model::Song& song,
    std::string_view ccli_licence);

/// Overlay tokens for the Bible reference box. Always contains every
/// ``k_bible_ref_variables`` key.
[[nodiscard]] std::map<std::string, std::string> bible_ref_token_values(
    const model::BiblePassage& passage);

/// ``runtime``'s sections, the one the first line on ``slide_index`` is in
/// active (``build_indicator_items_from_sections``).
[[nodiscard]] std::vector<IndicatorItem> build_indicator_items(
    const build::OutputRuntime& runtime,
    int slide_index,
    freeform::IndicatorLabel label = freeform::IndicatorLabel::Code);

/**
 * One item per entry of ``section_codes``: each entry is one section of the
 * play order (``OutputRuntime::verse_codes``), so a verse played twice running
 * shows twice. Nothing is merged here; whoever builds the list decides where a
 * section starts. ``current_section`` is the active entry (``-1`` = none).
 * Empty codes are skipped. A Bible verse code (``3:16``) is labelled by its
 * verse number, with its chapter only where the chapter changes. That is
 * ``IndicatorLabel::Code``; a section with no other ``label`` keeps its code.
 */
[[nodiscard]] std::vector<IndicatorItem> build_indicator_items_from_sections(
    std::span<const std::string> section_codes,
    int current_section,
    freeform::IndicatorLabel label = freeform::IndicatorLabel::Code);

/// First line mapped onto ``slide_index``, or ``-1`` if none.
[[nodiscard]] int first_line_on_slide(std::span<const int> line_to_slide, int slide_index);

/// ``5/10`` (1-based slide / total). Empty when ``slide_count < 1``.
[[nodiscard]] std::vector<IndicatorItem> slide_number_indicator(int slide_index, int slide_count);

/// What an indicator reads of a play: its sections, and where each line falls.
struct IndicatorSections {
    /// One code per section, in play order (``OutputRuntime::verse_codes``).
    std::span<const std::string> codes;
    /// Each line's section, ``-1`` for none (``OutputRuntime::verse_indices``).
    std::span<const int> line_section;
    /// Each line's slide (``OutputRuntime::line_to_slide``).
    std::span<const int> line_to_slide;
};

/// Where in a play a slide is: indices into ``IndicatorSections::codes``, -1
/// for none. ``next`` always has a label; ``current`` may not.
struct SectionCursor {
    int current = -1;
    int next = -1;

    [[nodiscard]] bool operator==(const SectionCursor&) const noexcept = default;
};

/// The section of ``line`` (below 0: the first line on ``slide_index``) and the
/// one after it. For Freeform, whose cursor steps through the lines of a slide,
/// so the next section may already be on it.
[[nodiscard]] SectionCursor section_at_line(const IndicatorSections& play, int line,
                                            int slide_index);

/// On a slide shown whole: the section it starts in, and the first one after
/// all it shows.
[[nodiscard]] SectionCursor section_on_slide(const IndicatorSections& play, int slide_index);

/// What an indicator set to ``look`` shows at ``cursor``: the sections of
/// ``codes`` it asks for, or the slide number. A section shown alone is active.
/// ``look.fallback`` applies when the current section has no label and nothing
/// else is left to show.
[[nodiscard]] std::vector<IndicatorItem> indicator_items(std::span<const std::string> codes,
                                                         SectionCursor cursor,
                                                         const freeform::IndicatorLook& look,
                                                         int slide_index,
                                                         int slide_count);

/// Live indicator content: ``indicator_items`` of ``play`` at
/// ``section_at_line``.
[[nodiscard]] std::vector<IndicatorItem> resolve_indicator_items(
    const IndicatorSections& play,
    int current_line,
    int slide_index,
    int slide_count,
    const freeform::IndicatorLook& look = {});

/// ``indicator_line`` as inline markup: ``<b>V1</b> <color=#808080>C1</color>``.
[[nodiscard]] std::string format_indicator_markup(
    const std::vector<IndicatorItem>& items,
    double gap = freeform::k_default_indicator_gap);

/**
 * Wall clock text.
 * ``hour24`` is 0-23 local time.
 */
[[nodiscard]] std::string format_wall_clock_hms(int hour24,
                                               int minute,
                                               int second,
                                               bool clock_24h,
                                               bool clock_seconds);

/// A timer's time: ``4:05``, ``1:04:05`` from an hour up, ``-0:45`` in
/// overtime.
[[nodiscard]] std::string format_timer(std::int64_t seconds);

/// The seconds of a length of time as people type one: minutes ("30"),
/// "4:05" or "1:04:05". None for anything else, or one longer than a timer
/// counts (``model::k_timer_max_length_s``).
[[nodiscard]] std::optional<int> parse_timer(std::string_view text);

}  // namespace seventhslide::scene
