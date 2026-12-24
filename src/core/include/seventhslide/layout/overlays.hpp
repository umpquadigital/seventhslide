#pragma once

// Title-slide overlays: positioned text boxes with ``{token}`` substitution.
// Plain C++20 (no Qt).

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/model/transition.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::layout {

/// Built-in template token names. ``songbooks`` lists every book a song is
/// in, with its number there ("Hymnal #45, Psalter #12"). ``key`` is the key
/// the song is played in (``playing_key_text``), ``written-key`` the one its
/// chords are written in, and ``capo`` the capo's fret, empty for none. The
/// last eight are the section tokens (``parse::k_section_tokens``), filled for
/// each slide.
inline constexpr std::string_view k_template_variables[] = {
    "song-title",
    "songbooks",
    "authors",
    "key",
    "written-key",
    "capo",
    "meter",
    "copyright",
    "ccli-number",
    "ccli-license",
    "current-verse",
    "current-verse-num",
    "current-verse-type",
    "current-verse-type-s",
    "next-verse",
    "next-verse-num",
    "next-verse-type",
    "next-verse-type-s",
};

/// The stage message's token. Not one of ``k_template_variables``, which read as
/// empty without a value: this one stays as written until ``fill_message``.
inline constexpr std::string_view k_message_token = "alert-message";

/// Tokens of one songbook, which the token names after a colon:
/// ``{songbook-number:Seventh-day Adventist Hymnal}`` is the song's number in
/// that book, ``{tune:...}`` the tune it sets the words to there. The name
/// matches whatever its case, and may be quoted. A song not in the book, or
/// with no number or tune there, has the token empty, so
/// ``{-songbook-number:...}`` drops its line.
inline constexpr std::string_view k_songbook_variables[] = {
    "songbook-number",
    "tune",
};

/// ``{token:book}`` as written in a theme: ``token`` (one of
/// ``k_songbook_variables``) of songbook ``book``.
[[nodiscard]] std::string songbook_token(std::string_view token, std::string_view book);

/// Every token a theme can use for a song, in the order a picker lists them:
/// ``k_template_variables``, with each of ``songbooks`` (book names, as the
/// library has them) giving its ``k_songbook_variables`` after ``songbooks``,
/// and ``k_message_token``.
/// A book whose name holds a brace cannot be named in a token: it is left
/// out.
[[nodiscard]] std::vector<std::string> template_token_names(
    const std::vector<std::string>& songbooks);

/// One run of an overlay row, placed: drawn in the box font with ``style``
/// on top (see ``span_font_style``).
struct OverlayRun {
    std::string text;
    model::TextStyle style;
    /// Left edge, from the row's left edge.
    double x = 0.0;
    /// Baseline, from the row's top (any ``baseline_rise_pct`` included).
    double baseline = 0.0;

    [[nodiscard]] bool operator==(const OverlayRun&) const noexcept = default;
};

/// A chord over a row of a box that shows chords, in the box's chord style.
struct OverlayChord {
    /// Display glyphs (typographic accidentals).
    std::string text;
    /// Left edge, from the row's left edge.
    double x = 0.0;
    /// Baseline, from the row's top.
    double baseline = 0.0;
    double size_px = 0.0;

    [[nodiscard]] bool operator==(const OverlayChord&) const noexcept = default;
};

/// One visual row of an overlay box: a logical line, or a piece of one that
/// wrapped.
struct OverlayRow {
    /// Its column's left, from the left of the box's content: 0 in a box of
    /// one column.
    double x = 0.0;
    /// Top, from the top of its column's content.
    double y = 0.0;
    /// Its paragraph's own alignment; empty = the box's.
    std::string align;
    double width = 0.0;
    double height = 0.0;
    /// How far its type reaches below it, in a font taller than its line height.
    double overhang = 0.0;
    std::vector<OverlayRun> runs;
    /// Chords over the runs (a box that shows chords, a line that has them).
    std::vector<OverlayChord> chords;

    [[nodiscard]] bool operator==(const OverlayRow&) const noexcept = default;
};

/// An overlay box broken into rows and measured: everything paint needs but
/// the box's position, alignment and colours. See ``lay_out_overlay``.
struct OverlayLayout {
    std::vector<OverlayRow> rows;
    /// Rows plus the gaps between logical lines (the margins excluded), and
    /// for type grown to fit, what reaches below the last row.
    double height = 0.0;
    /// What the box's type was scaled by to fit: 1 unless it shrank or grew.
    /// Paint sizes the box font by it; the rows' runs carry theirs.
    double font_scale = 1.0;

    [[nodiscard]] bool operator==(const OverlayLayout&) const noexcept = default;
};

/// One positioned flow box. Each line is a ``RichLine``: box bold, italic and
/// underline are baked into the run when the markup has no inline style of
/// its own, and left on the runs when it does.
struct OverlayBox : canvas::BoxRect, canvas::BoxType {
    /// Degrees clockwise about the box's middle: words and box together.
    double rotation = 0.0;
    std::vector<model::RichLine> lines;
    /// Extra room above each line, in px, when another is above it (a song's
    /// verse gap); empty = none. Parallel to ``lines``.
    std::vector<int> gaps_above;
    /// Read ``[chord]`` markers in ``lines`` as chords over their words, in
    /// ``chords``' style. Off, they are text like any other.
    bool show_chords = false;
    ChordStyle chords;
    /// Freeform object id when this box was compiled from a document object.
    std::string id;
    /// A title box that stays up on a blank (its theme element's setting).
    bool ignores_blank = false;
    /// Its place in the frame's stack when it paints as a box of its own (a
    /// title slide's, from its element's z). A box an object carries goes by
    /// the object's ``SceneObject::z``.
    int z = 0;
    /// The effects on its words (an outline, a text shadow). Its frame and
    /// the effects round that are its object's (the scene carries it).
    canvas::Effects effects;
    /// Its paragraphs: bullets, the spaces between, the indent, margins and
    /// fitting. Each line of ``lines`` is one paragraph.
    canvas::Paragraph paragraph;
    /// ``lines`` wrapped to the box and measured, filled when a scene frame
    /// is built (``scene::lay_out_frame_text``). Empty in templates and
    /// documents; paint lays out a box that arrives without it.
    std::optional<OverlayLayout> layout;

    [[nodiscard]] bool operator==(const OverlayBox&) const noexcept = default;
};

/// One overlay line. Unstyled markup becomes a single run carrying ``bold``,
/// ``italic`` and ``underline``; styled markup keeps each run's own style.
[[nodiscard]] model::RichLine styled_line(const model::RichLine& parsed,
                                          bool bold,
                                          bool italic,
                                          bool underline);

/// Full-canvas transparent overlay (boxes only; background is separate).
struct OverlayScene {
    std::vector<OverlayBox> boxes;

    [[nodiscard]] bool empty() const noexcept { return boxes.empty(); }
    [[nodiscard]] bool operator==(const OverlayScene&) const noexcept = default;
};

/// Token lookup key: trimmed and ASCII-lowercased. A songbook's token keeps
/// the book after its colon, trimmed and lowercased too, without the quotes
/// (straight or curly) it may be written in: ``Tune : "SDA Hymnal"`` is
/// ``tune:sda hymnal``.
[[nodiscard]] std::string token_key(std::string_view name);

/// The widest gap a box may set between its lines, in canvas pixels.
inline constexpr int k_max_line_gap = 300;

[[nodiscard]] double clamp_overlay_line_height(double raw) noexcept;
[[nodiscard]] int clamp_overlay_line_gap(int raw) noexcept;
[[nodiscard]] double clamp_overlay_letter_spacing(double raw) noexcept;

/**
 * Fill ``{token}`` / ``{-token}`` placeholders.
 *
 * Empty known tokens substitute to nothing by default (literal neighbors stay);
 * so does a songbook's token for a book ``values`` has not got. A leading
 * ``-`` inside the braces (``{-songbook-number:Hymnal}``) opts that token
 * into whole-line hide when its value is empty, for decoration lines that
 * mean nothing without their value. A token not known stays as written.
 */
[[nodiscard]] std::string substitute_variables(
    std::string_view text,
    const std::map<std::string, std::string>& values);

/// Every built-in token (``k_template_variables``), empty, overlaid with
/// ``song_vars``: what title overlays and the copyright notice fill from.
[[nodiscard]] std::map<std::string, std::string> song_token_values(
    const std::map<std::string, std::string>& song_vars);

/// Song -> built-in token map (keys from ``k_template_variables``, and each
/// of the song's songbooks' ``k_songbook_variables`` by ``songbook_token``).
/// ``ccli_licence`` fills ``ccli-license`` (church licence); ``ccli-number`` is
/// the song's CCLI catalog number. A book named twice gives the first's.
[[nodiscard]] std::map<std::string, std::string> song_template_vars(
    const model::Song& song,
    std::string_view ccli_licence = {});

/// Resolve template boxes (lines hold ``{token}`` text) into a scene: tokens
/// substituted, empty lines and boxes dropped, typography clamped.
[[nodiscard]] OverlayScene build_overlay_scene(
    const std::vector<OverlayBox>& templates,
    const std::map<std::string, std::string>& token_values);

/// Whether ``text`` holds the stage message's token.
[[nodiscard]] bool holds_message(std::string_view text);
[[nodiscard]] bool holds_message(const OverlayBox& box);

/// Put ``message`` (one line, plain text; empty for none) in place of its token
/// in ``box``. A line it leaves blank goes, and so does one with
/// ``{-alert-message}`` when there is no message.
void fill_message(OverlayBox& box, std::string_view message);

/// Whether any line of ``box`` has more than spaces.
[[nodiscard]] bool has_words(const OverlayBox& box);

/// Whether a title slide's ``overlay`` says anything of its own: a box with
/// words only while a message is up does not count.
[[nodiscard]] bool has_title_text(const OverlayScene& overlay);

/// Title slide: song vars only (no slots).
[[nodiscard]] OverlayScene build_title_overlay_scene(
    const std::vector<OverlayBox>& templates,
    const std::map<std::string, std::string>& song_vars);

}  // namespace seventhslide::layout
