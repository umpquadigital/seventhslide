#pragma once

// Title-slide overlays: positioned text boxes with ``{token}`` substitution.

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/canvas/scroll.hpp"
#include "seventhslide/canvas/text_link.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/rich_text.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::layout {

/// The stage message's token. A token that has no value reads as empty; this
/// one stays as written until ``fill_message``.
inline constexpr std::string_view k_message_token = "alert-message";
/// The token of the organization's name (``model::AppSettings::organization_name``).
inline constexpr std::string_view k_organization_token = "organization-name";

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
    /// The id of the Freeform object or theme element it was made from.
    std::string id;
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
    /// How its words move through it (layout/scroll.hpp says where they are).
    canvas::Scroll scroll;
    /// What fills ``lines`` as it plays, in place of its own words.
    canvas::TextLink text_link;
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

/// The value of ``key`` (a ``token_key``) in ``values``: none for one not
/// known, empty for a songbook's token of a book ``values`` has not got.
[[nodiscard]] std::optional<std::string_view> token_value(
    const std::map<std::string, std::string>& values, const std::string& key);

/// The widest gap a box may set between its lines, in canvas pixels.
inline constexpr int k_max_line_gap = 300;

[[nodiscard]] double clamp_overlay_line_height(double raw) noexcept;
[[nodiscard]] int clamp_overlay_line_gap(int raw) noexcept;
[[nodiscard]] double clamp_overlay_letter_spacing(double raw) noexcept;

/**
 * ``lines`` with their ``{token}`` / ``{-token}`` placeholders filled in, each
 * value as plain text in its token's style. A key keeps its case
 * (``TextStyle::keep_case``). A value's line breaks stay inside its run.
 *
 * A known token with no value fills in as nothing (its literal neighbors
 * stay); so does a songbook's token for a book ``values`` has not got. A
 * leading ``-`` inside the braces (``{-songbook-number:Hymnal}``) drops the
 * whole line when that value is empty, for decoration lines that mean nothing
 * without it. A line left blank stays, with its paragraph's settings. A token
 * not known stays as written, except that a section token is put in the
 * spelling ``parse::k_section_tokens`` gives it.
 */
[[nodiscard]] std::vector<model::RichLine> fill_tokens(
    const std::vector<model::RichLine>& lines,
    const std::map<std::string, std::string>& values);

/// ``song``'s values by token name, each of its songbooks'
/// ``k_songbook_variables`` by ``songbook_token``. ``songbooks`` lists every
/// book it is in, with its number there ("Hymnal #45, Psalter #12"); a book
/// named twice gives the first's. ``key`` is the key it is played in
/// (``playing_key_text``), ``written-key`` the one its chords are written in,
/// and ``capo`` the capo's fret, empty for none. ``ccli_licence`` (the
/// church's) fills ``ccli-license``; ``ccli-number`` is the song's own.
/// ``words-by`` and ``music-by`` are the authors credited for each.
/// ``shows-copyright`` is "yes", or empty for a song set not to show it.
[[nodiscard]] std::map<std::string, std::string> song_template_vars(
    const model::Song& song,
    std::string_view ccli_licence = {});

/// Resolve template boxes (lines hold ``{token}`` text) into a scene: tokens
/// filled in (``fill_tokens``), empty lines and boxes dropped, typography
/// clamped.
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

}  // namespace seventhslide::layout
