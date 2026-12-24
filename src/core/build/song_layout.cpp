#include "seventhslide/build/song_layout.hpp"

#include "seventhslide/build/even_wrap.hpp"
#include "seventhslide/layout/box_font.hpp"
#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>

namespace seventhslide::build {
namespace {

/// A lyric line as read once for every output.
struct LyricLine {
    /// The lyric as markup, chord markers removed.
    std::string text;
    /// ``text`` tokenised: every wrap and split of this line works on these.
    layout::StyledWords words;
    bool has_chord_markers = false;
    /// ``text`` with its chords (``lyric_with_chords``); empty when it has none.
    std::string chord_text;
    /// ``chord_text`` read as chords over words: what a box shows, and what
    /// the line reads as once saved as Freeform.
    layout::ChordLine chords;
    /// Per word of ``words``, the items of ``chords`` it carries
    /// (``chord_word_items``); empty when ``chords`` is.
    std::vector<layout::WrapRun> word_items;

    [[nodiscard]] layout::WrapRun whole() const noexcept { return {0, words.size()}; }
};

/**
 * A piece of a lyric line that plays as a row of its own: words of ``words``,
 * and the items of ``chords`` over them. Where a line has no word left to cut
 * at (chords alone, or one word with more chords than fit) a piece is cut at
 * the chord rows instead, and a piece can have chords and no words.
 */
struct LinePart {
    layout::WrapRun words;
    /// Nullopt when the line's words and chords could not be matched: such a
    /// piece of a line shows its words alone.
    std::optional<layout::WrapRun> items;
    /// What it reads as where it shows its chords, when it was cut at a chord
    /// row and so not at a word: the syllables under them.
    std::optional<std::string> chord_row_text;
};

/// What ``part`` reads as where it shows its chords.
[[nodiscard]] std::string chord_part_text(const LyricLine& line, const LinePart& part)
{
    return part.chord_row_text ? *part.chord_row_text : line.words.text(part.words);
}

/// The chord items a box showing chords draws ``part`` with, in a chord row:
/// its items, when it has chords where they can be placed. Nullopt for a part
/// with none, which is words like any other line's.
[[nodiscard]] std::optional<layout::WrapRun> shown_chords(const LyricLine& line,
                                                         const LinePart& part)
{
    if (!part.items) {
        return std::nullopt;
    }
    const auto items =
        std::span(line.chords.items).subspan(part.items->start, part.items->end - part.items->start);
    const bool any = std::ranges::any_of(items, [](const layout::ChordLineItem& item) {
        return item.kind == layout::ChordItemKind::Cell && item.cell.chord.has_value();
    });
    return any ? part.items : std::nullopt;
}

[[nodiscard]] LinePart whole_part(const LyricLine& line)
{
    return {.words = line.whole(), .items = layout::WrapRun{0, line.chords.items.size()}};
}

/// Words ``words`` of ``parent``, with the items that go with them.
[[nodiscard]] LinePart part_of(const LyricLine& line, const LinePart& parent, layout::WrapRun words)
{
    if (words == parent.words) {
        return parent;
    }
    LinePart out{.words = words};
    if (!parent.items || line.word_items.empty()) {
        return out;
    }
    out.items = layout::WrapRun{
        words.start == parent.words.start ? parent.items->start : line.word_items[words.start].start,
        words.end == parent.words.end ? parent.items->end : line.word_items[words.end - 1].end,
    };
    return out;
}

/**
 * Per lyric word, the items of ``chords`` over it, so a line split between
 * words splits its chords there too. ``chords`` is read from the lyric with its
 * chords (``lyric_with_chords``), which keeps every chord on a word, so its
 * runs of cells are the words. Should they not be, the result is empty and
 * parts of the line show no chords.
 */
[[nodiscard]] std::vector<layout::WrapRun> chord_word_items(const layout::ChordLine& chords,
                                                            std::size_t words)
{
    using layout::ChordItemKind;
    const auto& items = chords.items;
    std::vector<layout::WrapRun> out;
    std::size_t i = 0;
    while (i < items.size()) {
        if (items[i].kind == ChordItemKind::Space) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < items.size() && items[end].kind == ChordItemKind::Cell) {
            ++end;
        }
        out.push_back({i, end});
        i = end;
    }
    if (out.size() != words) {
        out.clear();
    }
    return out;
}

/// One type an output draws its lines in: ``type`` over the song box's.
struct LineFace {
    layout::FontStyle style;
    layout::RunMeasurer measure;
    int line_height = 0;
    /// What a chord line adds on top of ``line_height``.
    int chord_row = 0;

    LineFace(const theme::ResolvedTheme& theme,
             const canvas::LineType& type,
             layout::ITextMeasurer& measurer)
    {
        const auto& song = theme.song;
        style = layout::make_font_style(song, type);
        measure = layout::bind_run_measurer(measurer, style);
        line_height = measurer.line_height_px(style);
        chord_row = layout::chord_row_px(measurer, style, song.chords);
    }

    /// A row of ``runs``: as paint sizes it for its largest text.
    [[nodiscard]] int row_px(const model::RichLine& runs) const
    {
        const int pct = layout::row_size_pct(runs);
        if (pct == 100) {
            return line_height;
        }
        return static_cast<int>(
            layout::line_box_height_px(style.size_px * (pct / 100.0),
                                       layout::clamp_css_line_height(style.line_height)));
    }
};

/// How much of the box some of a line takes: its rows and their height.
struct LineExtent {
    int rows = 0;
    int px = 0;
};

/// One output's box and fonts, and how lines are measured in it.
struct LineLayoutCtx {
    const theme::ResolvedTheme& theme;
    layout::ITextMeasurer& measurer;
    /// The type the lines are drawn in: under follow-lines, the other lines'.
    LineFace base;
    /// The active line's type, where follow-lines measures differently in it.
    std::optional<LineFace> highlight;
    int avail_w = 1;
    int avail_h = 1;
    /// Which of a step's chord views (``SongStep::lyrics``) this output shows.
    std::size_t view = 0;

    /// The type lines are measured in other than while active.
    [[nodiscard]] static const canvas::LineType& base_type(const theme::ResolvedTheme& resolved)
    {
        static const canvas::LineType k_box_type;
        return resolved.behavior.follow_lines > 0 ? resolved.song.other_lines : k_box_type;
    }

    LineLayoutCtx(const theme::ResolvedTheme& resolved, layout::ITextMeasurer& text_measurer)
        : theme(resolved)
        , measurer(text_measurer)
        , base(resolved, base_type(resolved), text_measurer)
        , avail_w(std::max(1, resolved.song.width))
        , avail_h(std::max(1, resolved.song.height))
    {
        if (theme.behavior.follow_lines > 0) {
            LineFace active(theme, theme.song.active_line, measurer);
            if (active.style != base.style) {
                highlight.emplace(std::move(active));
            }
        }
    }

    [[nodiscard]] const LineFace& active_face() const { return highlight ? *highlight : base; }
    [[nodiscard]] double width() const noexcept { return static_cast<double>(avail_w); }

    /// The rows ``part`` of ``line`` is drawn in when it has no chord row over
    /// it. ``chords``: where chords show, a piece cut at a chord row is the
    /// syllables it was cut to, not the word they are of.
    [[nodiscard]] std::vector<model::RichLine> word_rows(const LineFace& face,
                                                         const LyricLine& line,
                                                         const LinePart& part,
                                                         bool chords) const
    {
        if (chords && part.chord_row_text) {
            const auto cut = layout::StyledWords::marked(*part.chord_row_text);
            return layout::wrap_styled_rows(cut, {0, cut.size()}, face.measure, width());
        }
        return layout::wrap_styled_rows(line.words, part.words, face.measure, width());
    }

    /// The rows items ``run`` of ``line`` are drawn in, chords over words: a
    /// syllable wider than the box takes several.
    [[nodiscard]] int chord_rows(const LineFace& face, const LyricLine& line, layout::WrapRun run) const
    {
        const auto drawn = layout::wrap_chord_line(layout::chord_line_part(line.chords, run), face.style,
                                                   theme.song.chords, measurer, width());
        return std::max(1, static_cast<int>(drawn.rows.size()));
    }

    /// What ``part`` of ``line`` takes in ``face``: with its chords over it
    /// when ``chords`` and they can be placed, else its words alone (nothing
    /// for a part with no words).
    [[nodiscard]] LineExtent extent(const LineFace& face,
                                    const LyricLine& line,
                                    const LinePart& part,
                                    bool chords) const
    {
        if (const auto run = chords ? shown_chords(line, part) : std::nullopt) {
            const int count = chord_rows(face, line, *run);
            return {count, count * (face.line_height + face.chord_row)};
        }
        if (line.words.empty()) {
            return {1, face.line_height};  // text with no words paints as one row
        }
        LineExtent out;
        for (const auto& row : word_rows(face, line, part, chords)) {
            ++out.rows;
            out.px += face.row_px(row);
        }
        return out;
    }

    /// Whether ``part`` fits the box in ``face``, ``extra`` above it. A single
    /// row always does: there is no less of it to show.
    [[nodiscard]] bool fits(const LineFace& face,
                            const LyricLine& line,
                            const LinePart& part,
                            bool chords,
                            int extra) const
    {
        const auto taken = extent(face, line, part, chords);
        return taken.rows <= 1 || taken.px + extra <= avail_h;
    }
};

/// How a lyric line measures on one output.
struct MeasuredLine {
    bool shows_chords = false;
    /// The whole line's height at the box's size and while it is active.
    int base_px = 0;
    int active_px = 0;
    /// Verse gap above the line.
    int extra_px = 0;

    /// Whether the box shows the whole line, at every size it is drawn at.
    [[nodiscard]] bool fits(const LineLayoutCtx& lay) const noexcept
    {
        return std::max(base_px, active_px) + extra_px <= lay.avail_h;
    }
};

/// ``line`` measured on ``lay``'s output; nullopt when that output shows
/// nothing for it (a blank line, or chords with no words where chords are
/// hidden). ``first`` when it is the first line of its verse that output
/// shows, which takes the gap before a verse.
[[nodiscard]] std::optional<MeasuredLine> measure_line(const LyricLine& line,
                                                       bool first,
                                                       int v_idx,
                                                       const std::vector<std::string>& verse_codes,
                                                       const LineLayoutCtx& lay)
{
    MeasuredLine m;
    m.shows_chords = lay.theme.song.show_chords && line.has_chord_markers;
    if (m.shows_chords) {
        // Chord-only lines still "render" (non-empty cells).
        if (line.chords.items.empty() && line.text.empty()) {
            return std::nullopt;
        }
    } else if (line.text.empty()) {
        return std::nullopt;
    }

    const auto whole = whole_part(line);
    m.base_px = lay.extent(lay.base, line, whole, m.shows_chords).px;
    m.active_px = lay.highlight ? lay.extent(*lay.highlight, line, whole, m.shows_chords).px
                                : m.base_px;

    if (lay.theme.behavior.fluid_slides && first && v_idx > 0
        && lay.theme.behavior.verse_gap > 0
        && !parse::same_verse_sections(
            verse_codes[static_cast<std::size_t>(v_idx - 1)],
            verse_codes[static_cast<std::size_t>(v_idx)])) {
        m.extra_px = lay.theme.behavior.verse_gap;
    }
    return m;
}

/// ``part`` cut between its chord rows into pieces that fit: the last way left
/// to make room, once it is down to chords alone or one word and its chords.
/// ``run`` is the chord items it shows (shown_chords). The piece with the word
/// has its words; the others have none. A syllable that does not fit alone
/// still stands alone.
[[nodiscard]] std::vector<LinePart> cut_at_chord_rows(const LineLayoutCtx& lay,
                                                      const LineFace& face,
                                                      const LyricLine& line,
                                                      const LinePart& part,
                                                      layout::WrapRun run,
                                                      int extra)
{
    const auto items = std::span(line.chords.items).subspan(run.start, run.end - run.start);
    const auto rows = layout::wrap_chord_items(items, face.style,
                                               layout::chord_font(face.style, lay.theme.song.chords),
                                               lay.measurer, lay.width());
    const int row_px = face.line_height + face.chord_row;
    const int per_piece = std::max(1, (lay.avail_h - extra) / std::max(1, row_px));
    const auto items_of = [&](std::size_t first, std::size_t last) {
        return layout::WrapRun{run.start + rows[first].start, run.start + rows[last].end};
    };
    std::vector<LinePart> out;
    bool word_placed = false;
    for (std::size_t r = 0, next = 0; r < rows.size(); r = next) {
        next = r + 1;
        while (next < rows.size() && lay.chord_rows(face, line, items_of(r, next)) <= per_piece) {
            ++next;
        }
        const auto shown = items_of(r, next - 1);
        LinePart piece{.words = {part.words.start, part.words.start}, .items = shown};
        const auto cells = std::span(line.chords.items).subspan(shown.start, shown.end - shown.start);
        piece.chord_row_text = model::format_inline_markup(layout::chord_items_lyric(cells));
        if (!word_placed && std::ranges::any_of(cells, [](const layout::ChordLineItem& item) {
                return !item.cell.syllable.empty();
            })) {
            piece.words = part.words;
            word_placed = true;
        } else if (word_placed) {
            piece.words = {part.words.end, part.words.end};
        }
        out.push_back(piece);
    }
    return out;
}

/// ``part`` of ``line`` (its ``index``th) in pieces that fit in ``face``.
[[nodiscard]] std::vector<LinePart> split_part(const LineLayoutCtx& lay,
                                               const LineFace& face,
                                               const LyricLine& line,
                                               const MeasuredLine& m,
                                               const LinePart& part,
                                               std::size_t index)
{
    const int extra = index == 0 ? m.extra_px : 0;
    const layout::RunFits fits = [&](layout::WrapRun words) {
        return lay.fits(face, line, part_of(line, part, words), m.shows_chords, extra);
    };
    std::vector<LinePart> out;
    for (const auto& words : layout::split_word_runs_to_fit(line.words, part.words, fits)) {
        const auto piece = part_of(line, part, words);
        const auto run = m.shows_chords ? shown_chords(line, piece) : std::nullopt;
        if (run && !lay.fits(face, line, piece, true, extra)) {
            const auto cut = cut_at_chord_rows(lay, face, line, piece, *run, extra);
            out.insert(out.end(), cut.begin(), cut.end());
        } else {
            out.push_back(piece);
        }
    }
    return out;
}

/// Lyric line ``moved`` (markup with chord markers, already moved as its
/// view shows them) as it is measured and drawn: without its changes of key,
/// which the chords have followed. A line that held nothing else is blank.
[[nodiscard]] LyricLine lyric_line(std::string_view moved)
{
    const auto raw = layout::without_key_changes(moved);
    LyricLine lyric;
    lyric.text = layout::lyric_without_chords(raw);
    lyric.words = layout::StyledWords::marked(lyric.text);
    lyric.has_chord_markers = layout::has_chords(raw);
    if (lyric.has_chord_markers) {
        lyric.chord_text = layout::lyric_with_chords(raw);
        lyric.chords = layout::parse_chord_line(lyric.chord_text);
        lyric.word_items = chord_word_items(lyric.chords, lyric.words.size());
    }
    return lyric;
}

/// One step through the song, in play order.
struct SongStep {
    enum class Kind { Title, SplitMarker, Lyric };
    Kind kind = Kind::Lyric;
    int v_idx = 0;
    /// The line once per chord view, as an output shows it
    /// (``LineLayoutCtx::view``): the chords as they sound, then, where some
    /// output shows capo shapes, as those. Only the chord names differ, so
    /// the words, items and parts of one serve every view.
    std::vector<LyricLine> lyrics;
    /// Per output, in the order given; nullopt where it shows nothing.
    std::vector<std::optional<MeasuredLine>> measured;
    /// The parts the line is split into, the same for every output; empty =
    /// shown whole everywhere.
    std::vector<LinePart> parts;
    /// Some output shows it. A line none shows (blank) takes no row.
    bool shown = false;
};

/// Measure ``step``'s line on every output and settle its parts. An output
/// that cannot show the line whole, at every size it draws it at, refines the
/// parts settled on so far: subdividing a part never makes it stop fitting a
/// box it already fit (less wraps to no more rows), so the result fits all of
/// them. An output that takes its slide breaks from another (``leads``) is
/// measured but settles nothing: its line takes a row only where another
/// output shows it. ``shown_in_verse`` says, per output, whether it has shown
/// a line of this verse yet, and is kept up to date.
void plan_parts(SongStep& step,
                const std::vector<std::string>& verse_codes,
                const std::vector<LineLayoutCtx>& lays,
                const std::vector<int>& leads,
                std::vector<bool>& shown_in_verse)
{
    step.measured.reserve(lays.size());
    for (std::size_t o = 0; o < lays.size(); ++o) {
        const auto& lay = lays[o];
        const LyricLine& line = step.lyrics[lay.view];
        auto m = measure_line(line, !shown_in_verse[o], step.v_idx, verse_codes, lay);
        step.measured.push_back(m);
        if (!m) {
            continue;
        }
        shown_in_verse[o] = true;
        if (leads[o] >= 0) {
            continue;
        }
        step.shown = true;
        if (m->fits(lay)) {
            continue;
        }
        if (step.parts.empty()) {
            step.parts.push_back(whole_part(line));
        }
        auto refine = [&](const LineFace& face) {
            std::vector<LinePart> refined;
            refined.reserve(step.parts.size());
            for (std::size_t k = 0; k < step.parts.size(); ++k) {
                const LinePart& part = step.parts[k];
                if (lay.fits(face, line, part, m->shows_chords, k == 0 ? m->extra_px : 0)) {
                    refined.push_back(part);
                    continue;
                }
                const auto pieces = split_part(lay, face, line, *m, part, k);
                refined.insert(refined.end(), pieces.begin(), pieces.end());
            }
            step.parts = std::move(refined);
        };
        refine(lay.base);
        if (lay.highlight) {
            refine(*lay.highlight);
        }
    }
}

/// ``verse``'s lines, without their line breaks.
[[nodiscard]] std::vector<std::string_view> lines_of(std::string_view verse)
{
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (true) {
        const auto nl = verse.find('\n', start);
        if (nl == std::string_view::npos) {
            out.push_back(verse.substr(start));
            return out;
        }
        out.push_back(verse.substr(start, nl - start));
        start = nl + 1;
    }
}

/// Whether ``a`` and ``b`` have as many verses, each of as many lines: the
/// same song with its chords moved two ways, as read_song reads them side by
/// side.
[[nodiscard]] bool same_lines(const parse::LyricsBlocks& a, const parse::LyricsBlocks& b)
{
    return a.verses.size() == b.verses.size()
        && std::ranges::equal(a.verses, b.verses, [](const std::string& x, const std::string& y) {
               return std::ranges::count(x, '\n') == std::ranges::count(y, '\n');
           });
}

/**
 * Read the song once per chord view: every line tokenised once a view,
 * measured once per output, and - where some output cannot show a line whole
 * - split into parts that fit every output that uses them (as
 * chunk_bible_verse does for verses).
 *
 * The player has one cursor for all outputs, so every output needs the same
 * rows; outputs still group them into slides their own way (four lines a
 * slide on one, two on another). An output with room shows a split line whole
 * and holds it across the parts' rows. A line only some outputs show (chords
 * with no words, where chords are hidden) keeps its row; the others stay on
 * their slide for it. ``views`` holds the lyrics once per chord view, their
 * chords moved as it shows them, with the same lines (``same_lines``).
 */
[[nodiscard]] std::vector<SongStep> read_song(std::span<const parse::LyricsBlocks> views,
                                              const std::vector<LineLayoutCtx>& lays,
                                              const std::vector<int>& leads)
{
    const parse::LyricsBlocks& blocks = views.front();
    std::vector<SongStep> steps;
    for (std::size_t v = 0; v < blocks.verses.size(); ++v) {
        const auto v_idx = static_cast<int>(v);
        const std::string_view code =
            v < blocks.verse_codes.size() ? std::string_view(blocks.verse_codes[v]) : "";
        if (parse::is_title_code(code)) {
            steps.push_back({.kind = SongStep::Kind::Title, .v_idx = v_idx});
            continue;
        }
        std::vector<std::vector<std::string_view>> lines;
        lines.reserve(views.size());
        for (const auto& view : views) {
            lines.push_back(lines_of(view.verses[v]));
        }
        // Each output's gap before the verse goes on the first line it shows.
        std::vector<bool> shown_in_verse(lays.size(), false);
        for (std::size_t i = 0; i < lines.front().size(); ++i) {
            SongStep step{.v_idx = v_idx};
            if (model::is_forced_split_marker(util::trim(lines.front()[i]))) {
                step.kind = SongStep::Kind::SplitMarker;
            } else {
                step.lyrics.reserve(views.size());
                for (const auto& view_lines : lines) {
                    step.lyrics.push_back(lyric_line(view_lines[i]));
                }
                plan_parts(step, blocks.verse_codes, lays, leads, shown_in_verse);
            }
            steps.push_back(std::move(step));
        }
    }
    return steps;
}

/// ``line``'s chords cut at ``parts``: each part's words with the chords over
/// them, as their own markers. Empty for a part with none, and for every part
/// when the parts cannot be found in the line.
[[nodiscard]] std::vector<std::string> parts_chord_text(const LyricLine& line,
                                                        const std::vector<LinePart>& parts)
{
    std::vector<std::string> out(parts.size());
    if (line.chord_text.empty()) {
        return out;
    }
    auto plain_of = [](std::string_view markup) {
        return model::plain_text_lines(model::parse_markup_lines(markup));
    };
    auto has_marker = [](const layout::ChordLineItem& item) {
        return item.kind == layout::ChordItemKind::Cell && item.cell.chord.has_value();
    };
    const auto taken = layout::take_chord_marks(line.chord_text);
    if (taken.marks.size() != static_cast<std::size_t>(std::ranges::count_if(line.chords.items, has_marker))) {
        return out;
    }
    const std::string whole = plain_of(taken.markup);
    // The markers come in the order of the cells that hold them.
    std::size_t next_mark = 0;
    std::size_t from = 0;
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const auto& run = parts[k].items;
        if (!run) {
            return std::vector<std::string>(parts.size());
        }
        const std::string text = chord_part_text(line, parts[k]);
        const std::string plain = plain_of(text);
        const auto at = whole.find(plain, from);
        if (at == std::string::npos) {
            return std::vector<std::string>(parts.size());
        }
        from = at + plain.size();
        const auto items = std::span(line.chords.items).subspan(run->start, run->end - run->start);
        std::vector<layout::ChordMark> marks;
        for (const auto& item : items) {
            if (has_marker(item)) {
                const auto& mark = taken.marks[next_mark++];
                marks.push_back({mark.at - std::min(mark.at, at), mark.chord});
            }
        }
        if (!marks.empty()) {
            out[k] = layout::put_chord_marks(text, marks);
        }
    }
    return out;
}

/// ``part`` of ``line`` as a line of ``lay``'s output, ``extra`` above it.
[[nodiscard]] LayoutLine lay_out_part(const LineLayoutCtx& lay,
                                      const LyricLine& line,
                                      const MeasuredLine& m,
                                      const LinePart& part,
                                      int extra)
{
    LayoutLine ln;
    ln.extra_px = extra;
    const auto chords = m.shows_chords ? shown_chords(line, part) : std::nullopt;
    const int base = lay.extent(lay.base, line, part, m.shows_chords).px;
    ln.base_height_px = base + extra;
    ln.active_height_px =
        lay.extent(lay.active_face(), line, part, m.shows_chords).px + extra;
    if (chords) {
        ln.has_chord_layout = true;
        ln.chords = layout::chord_line_part(line.chords, *chords);  // paint wraps it
        ln.line_height_px = lay.base.line_height + lay.base.chord_row;
        return ln;
    }
    // Paint has no word-wrap of its own: a line needing more than one row at
    // full box width carries its rows (evening may replace them later). Evening
    // assumes even rows of whole words.
    const auto rows = lay.word_rows(lay.base, line, part, m.shows_chords);
    ln.line_height_px = lay.base.line_height;
    for (const auto& row : rows) {
        ln.line_height_px = std::max(ln.line_height_px, lay.base.row_px(row));
    }
    if (rows.size() > 1) {
        ln.wrap_fragments.reserve(rows.size());
        for (const auto& row : rows) {
            ln.wrap_fragments.push_back(model::format_inline_markup(row));
        }
    }
    ln.evenable = std::ranges::all_of(rows, [](const model::RichLine& row) {
        return layout::row_size_pct(row) == 100;
    }) && !part.chord_row_text
        && !layout::has_word_wider_than(line.words, part.words, lay.base.measure, lay.width());
    return ln;
}

/// Whether output ``o`` shows ``step``'s line in its parts rather than whole.
[[nodiscard]] bool shown_in_parts(const SongStep& step, std::size_t o, const LineLayoutCtx& lay)
{
    const auto& m = step.measured[o];
    return m && !step.parts.empty() && !m->fits(lay);
}

/// The output whose slides another shows (``compute_song_layouts``' ``leads``):
/// how it was laid out, and its result.
struct Lead {
    std::size_t index = 0;
    const LineLayoutCtx& lay;
    const LayoutResult& result;
};

/// Lay out one planned lyric line on output ``o``: whole when it fits there
/// (covering every row of the parts), else as the parts it shows something for.
/// An output showing ``lead``'s slides splits it where ``lead`` does.
void emit_lyric(const SongStep& step,
                std::size_t o,
                const LineLayoutCtx& lay,
                const Lead* lead,
                std::string_view verse_label,
                layout::SlideGrouper& grouper,
                std::vector<LayoutLine>& lines,
                std::vector<int>& row_lines)
{
    const std::size_t row_count = std::max<std::size_t>(1, step.parts.size());
    const auto& m = step.measured[o];
    if (!m) {
        row_lines.insert(row_lines.end(), row_count, -1);
        return;
    }
    const LyricLine& line = step.lyrics[lay.view];
    // What the line list and Save as Freeform read: the chords as they sound,
    // whichever this output shows. The parts are the same in every view.
    const LyricLine& played = step.lyrics.front();
    auto add = [&](LayoutLine ln) {
        const int idx = static_cast<int>(lines.size());
        const int base_px = ln.base_height_px;
        const int active = ln.active_height_px;
        grouper.add_line(idx, base_px, active, ln.verse_index);
        lines.push_back(std::move(ln));
        return idx;
    };

    const bool in_parts =
        lead != nullptr ? shown_in_parts(step, lead->index, lead->lay) : shown_in_parts(step, o, lay);
    if (!in_parts) {
        LayoutLine ln = lay_out_part(lay, line, *m, whole_part(line), m->extra_px);
        ln.text = line.text;
        ln.chord_text = played.chord_text;
        ln.label = std::string(verse_label);
        ln.verse_index = step.v_idx;
        // Held across rows other outputs split it into, it has no one place
        // to be evened from.
        ln.evenable = ln.evenable && step.parts.empty();
        row_lines.insert(row_lines.end(), row_count, add(std::move(ln)));
        return;
    }

    const auto& parts = step.parts;
    const auto chord_texts = parts_chord_text(played, parts);
    // A part with no words shows nothing where chords are hidden; its row stays
    // on the slide before.
    auto shown_here = [&](const LinePart& part) {
        return (m->shows_chords && (shown_chords(line, part) || part.chord_row_text))
            || part.words.start < part.words.end;
    };
    const auto shown_parts = static_cast<std::size_t>(std::ranges::count_if(parts, shown_here));
    std::size_t number = 0;
    for (std::size_t k = 0; k < parts.size(); ++k) {
        if (!shown_here(parts[k])) {
            row_lines.push_back(-1);
            continue;
        }
        ++number;
        LayoutLine ln = lay_out_part(lay, line, *m, parts[k], k == 0 ? m->extra_px : 0);
        ln.text = m->shows_chords ? chord_part_text(line, parts[k])
                                  : line.words.text(parts[k].words);
        ln.chord_text = chord_texts[k];
        if (shown_parts > 1) {
            const std::string of = std::to_string(number) + "/" + std::to_string(shown_parts);
            ln.label = verse_label.empty() ? "Part " + of
                                           : std::string(verse_label) + " (" + of + ")";
        } else {
            ln.label = std::string(verse_label);
        }
        ln.verse_index = step.v_idx;
        row_lines.push_back(add(std::move(ln)));
    }
}

/// ``lead``'s slides holding this output's ``lines``: each on the slide
/// ``lead`` shows on the first row it covers (``row_lines``), in order, every
/// one active. A title slide's own line is the title. A slide this output
/// shows nothing on is empty.
[[nodiscard]] std::vector<layout::SlideGroup> lead_groups(const std::vector<int>& row_lines,
                                                          const std::vector<LayoutLine>& lines,
                                                          const LayoutResult& lead)
{
    std::vector<layout::SlideGroup> groups(lead.groups.size());
    for (std::size_t g = 0; g < groups.size(); ++g) {
        groups[g].is_title = lead.groups[g].is_title;
    }
    const auto slides = row_to_slide(lead);
    int last = -1;
    for (std::size_t r = 0; r < row_lines.size() && r < slides.size(); ++r) {
        const int line = row_lines[r];
        const auto slide = static_cast<std::size_t>(slides[r]);
        // A line held across rows is listed once.
        if (line <= last || slide >= groups.size()) {
            continue;
        }
        last = line;
        auto& g = groups[slide];
        g.indices.push_back(line);
        ++g.active_count;
        if (g.is_title && lines[static_cast<std::size_t>(line)].is_title) {
            g.owner_line = line;
        }
    }
    return groups;
}

[[nodiscard]] LayoutResult layout_output(const std::vector<SongStep>& steps,
                                         std::size_t o,
                                         const LineLayoutCtx& lay,
                                         const Lead* lead,
                                         const parse::LyricsBlocks& blocks)
{
    const auto& theme = lay.theme;
    layout::SlideGrouper grouper(lay.avail_h, theme.behavior.follow_lines,
                                 theme.behavior.prevent_mixed_active,
                                 theme.behavior.active_lines_only);
    std::vector<LayoutLine> lines;
    std::vector<int> row_lines;
    int prev_verse = -1;

    for (const auto& step : steps) {
        if (step.kind == SongStep::Kind::Title) {
            prev_verse = step.v_idx;
            grouper.flush_buffer();
            LayoutLine title;
            title.label = blocks.verse_codes[static_cast<std::size_t>(step.v_idx)];
            title.verse_index = step.v_idx;
            title.base_height_px = lay.base.line_height;
            title.active_height_px = lay.base.line_height;
            title.line_height_px = lay.base.line_height;
            title.evenable = false;
            title.is_title = true;
            const int idx = static_cast<int>(lines.size());
            lines.push_back(std::move(title));
            row_lines.push_back(idx);
            layout::SlideGroup g;
            g.indices = {idx};
            g.active_count = 1;
            g.is_title = true;
            g.owner_line = idx;
            grouper.push_group(std::move(g));
            continue;
        }
        if (step.v_idx != prev_verse) {
            prev_verse = step.v_idx;
            if (!theme.behavior.fluid_slides) {
                grouper.flush_buffer();
            }
        }
        if (step.kind == SongStep::Kind::SplitMarker) {
            // Paging: author split starts a new slide. Fluid: ignore like verse
            // boundaries - the marker is never painted.
            if (!theme.behavior.fluid_slides) {
                grouper.flush_buffer();
            }
            continue;
        }
        if (!step.shown) {
            continue;
        }
        const auto v = static_cast<std::size_t>(step.v_idx);
        const std::string_view label =
            v < blocks.verse_codes.size() ? std::string_view(blocks.verse_codes[v]) : "";
        emit_lyric(step, o, lay, lead, label, grouper, lines, row_lines);
    }
    grouper.flush_buffer();

    LayoutResult result;
    result.verse_codes = blocks.verse_codes;
    result.groups = lead != nullptr ? lead_groups(row_lines, lines, lead->result)
                                    : grouper.take_groups();
    result.lines = std::move(lines);
    result.row_lines = std::move(row_lines);
    apply_even_wrap_if_enabled(
        result, theme, lay.base.measure, lay.width(), static_cast<double>(lay.avail_h));
    result.line_to_slide = layout::build_line_to_slide(result.groups, result.lines.size());
    return result;
}

}  // namespace

std::vector<LayoutResult> compute_song_layouts(
    const std::vector<const theme::ResolvedTheme*>& themes,
    layout::ITextMeasurer& measurer,
    std::string_view lyrics,
    std::string_view verse_order,
    bool suppress_titles,
    const SongChords& chords,
    const std::vector<int>& leads)
{
    // The chords as they sound, then - only where some output shows capo
    // shapes, and they differ - as those.
    std::vector<music::Transposition> moves{chords.sounding};
    std::vector<LineLayoutCtx> lays;
    lays.reserve(themes.size());
    for (const auto* theme : themes) {
        auto& lay = lays.emplace_back(*theme, measurer);
        if (theme->song.chord_shapes == theme::ChordShapes::Capo && chords.capo_shapes != chords.sounding) {
            if (moves.size() == 1) {
                moves.push_back(chords.capo_shapes);
            }
            lay.view = 1;
        }
    }
    // Moved before the play order is read: a change of key holds for the
    // chords written after it, wherever they are played.
    std::vector<parse::LyricsBlocks> views;
    views.reserve(moves.size());
    for (const auto& move : moves) {
        views.push_back(
            parse::parse_verses(layout::transpose_lyrics(lyrics, move), verse_order, suppress_titles));
    }
    // Moving chords never makes or takes a line; were it ever to, every
    // output shows the chords as they sound rather than lines out of step.
    if (views.size() > 1 && !same_lines(views.front(), views.back())) {
        views.resize(1);
        for (auto& lay : lays) {
            lay.view = 0;
        }
    }
    const parse::LyricsBlocks& blocks = views.front();
    // Only another output that breaks its own can lead.
    const auto breaks_own = [&leads](std::size_t o) { return o >= leads.size() || leads[o] < 0; };
    std::vector<int> lead_of(lays.size(), -1);
    for (std::size_t o = 0; o < lays.size() && o < leads.size(); ++o) {
        const int l = leads[o];
        const auto lead = static_cast<std::size_t>(l);
        if (l >= 0 && lead < lays.size() && lead != o && breaks_own(lead)) {
            lead_of[o] = l;
        }
    }
    const auto steps = read_song(views, lays, lead_of);

    // The outputs that break their own first: the others show their slides.
    std::vector<LayoutResult> out(lays.size());
    for (const bool led : {false, true}) {
        for (std::size_t o = 0; o < lays.size(); ++o) {
            if ((lead_of[o] >= 0) != led) {
                continue;
            }
            std::optional<Lead> lead;
            if (led) {
                const auto l = static_cast<std::size_t>(lead_of[o]);
                lead.emplace(Lead{l, lays[l], out[l]});
            }
            out[o] = layout_output(steps, o, lays[o], lead ? &*lead : nullptr, blocks);
        }
    }
    return out;
}

LayoutResult compute_song_layout(
    const theme::ResolvedTheme& theme,
    layout::ITextMeasurer& measurer,
    std::string_view lyrics,
    std::string_view verse_order,
    bool suppress_titles,
    const SongChords& chords)
{
    return std::move(
        compute_song_layouts({&theme}, measurer, lyrics, verse_order, suppress_titles, chords).front());
}

std::vector<int> row_to_slide(const LayoutResult& layout)
{
    std::vector<int> out;
    out.reserve(layout.row_lines.size());
    int held = -1;
    for (const int line : layout.row_lines) {
        if (line >= 0 && line < static_cast<int>(layout.line_to_slide.size())) {
            held = layout.line_to_slide[static_cast<std::size_t>(line)];
        }
        out.push_back(held);
    }
    // Rows before this output's first line show its first slide.
    for (int& slide : out) {
        if (slide >= 0) {
            break;
        }
        slide = 0;
    }
    return out;
}

bool needs_verse_gap(const LayoutResult& layout,
                     bool fluid_slides,
                     int verse_gap,
                     int line_index,
                     int prev_line_index)
{
    if (!fluid_slides || verse_gap <= 0) {
        return false;
    }
    const int line_count = static_cast<int>(layout.lines.size());
    if (line_index < 0 || prev_line_index < 0 || line_index >= line_count
        || prev_line_index >= line_count) {
        return false;
    }
    const int v_idx = layout.lines[static_cast<std::size_t>(line_index)].verse_index;
    const int prev_v_idx = layout.lines[static_cast<std::size_t>(prev_line_index)].verse_index;
    if (v_idx == prev_v_idx) {
        return false;
    }
    const int code_count = static_cast<int>(layout.verse_codes.size());
    if (v_idx < 0 || prev_v_idx < 0 || v_idx >= code_count || prev_v_idx >= code_count) {
        return true;
    }
    return !parse::same_verse_sections(layout.verse_codes[static_cast<std::size_t>(prev_v_idx)],
                                       layout.verse_codes[static_cast<std::size_t>(v_idx)]);
}

std::vector<std::string> upcoming_lines(const LayoutResult& layout,
                                        int slide_index,
                                        theme::UpcomingShows shows,
                                        int count)
{
    std::vector<std::string> out;
    const auto& groups = layout.groups;
    const auto& lines = layout.lines;
    if (slide_index < 0 || slide_index >= static_cast<int>(groups.size())) {
        return out;
    }
    const auto shown = [&lines](int i) -> const LayoutLine* {
        if (i < 0 || i >= static_cast<int>(lines.size())) {
            return nullptr;
        }
        const auto& ln = lines[static_cast<std::size_t>(i)];
        if (ln.is_title || model::plain_text(model::parse_inline_markup(ln.text)).empty()) {
            return nullptr;
        }
        return &ln;
    };

    if (shows == theme::UpcomingShows::NextSlide) {
        for (auto g = static_cast<std::size_t>(slide_index) + 1; g < groups.size(); ++g) {
            if (groups[g].is_title) {
                continue;
            }
            const auto& next = groups[g];
            const auto own = std::min(static_cast<std::size_t>(std::max(0, next.active_count)),
                                      next.indices.size());
            for (std::size_t k = 0; k < own; ++k) {
                if (const auto* ln = shown(next.indices[k])) {
                    out.push_back(ln->text);
                }
            }
            break;
        }
        return out;
    }

    // The last line this slide shows as its own: a title slide's is its
    // title, not the lyrics it borrows. A slide with none (one another
    // output's breaks make, holding only what this output does not show)
    // goes by the nearest slide before it that has one.
    int last_own = -1;
    for (int g = slide_index; g >= 0 && last_own < 0; --g) {
        const auto& here = groups[static_cast<std::size_t>(g)];
        if (here.is_title) {
            last_own = here.owner_line >= 0 ? here.owner_line
                       : here.indices.empty() ? -1
                                              : here.indices.front();
        } else if (here.active_count > 0 && !here.indices.empty()) {
            const auto own =
                std::min(static_cast<std::size_t>(here.active_count), here.indices.size());
            last_own = here.indices[own - 1];
        }
    }
    for (int i = last_own + 1;
         i < static_cast<int>(lines.size()) && static_cast<int>(out.size()) < count; ++i) {
        if (const auto* ln = shown(i)) {
            out.push_back(ln->text);
        }
    }
    return out;
}

int painted_line_height_px(const LayoutLine& line,
                           const theme::ResolvedTheme& theme,
                           layout::ITextMeasurer& measurer)
{
    if (line.is_title) {
        return 0;
    }
    // In the type lines are measured in other than while active.
    const LineFace face(theme, LineLayoutCtx::base_type(theme), measurer);
    const double width = static_cast<double>(std::max(1, theme.song.width));
    if (line.has_chord_layout) {
        const auto rows =
            layout::wrap_chord_line(line.chords, face.style, theme.song.chords, measurer, width);
        return std::max(1, static_cast<int>(rows.rows.size()))
            * (face.line_height + face.chord_row);
    }
    int px = 0;
    const auto words = layout::StyledWords::marked(line.text);
    for (const auto& row : layout::wrap_styled_rows(words, {0, words.size()}, face.measure, width)) {
        px += face.row_px(row);
    }
    return std::max(px, face.line_height);
}

}  // namespace seventhslide::build
