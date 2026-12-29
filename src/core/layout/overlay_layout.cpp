#include "seventhslide/layout/overlay_layout.hpp"

#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/shrink_fit.hpp"
#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <QString>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::layout {
namespace {

/// The size a run counts as in its row's height: the box size at its scale.
[[nodiscard]] double run_size_px(const OverlayBox& box, const model::TextStyle& style) noexcept
{
    return style.size_px > 0.0 ? style.size_px : box.font_size * (std::max(1, style.size_pct) / 100.0);
}

[[nodiscard]] FontStyle overlay_font(const OverlayBox& box, double size_px)
{
    return {.family = box.font_family,
            .size_px = size_px,
            .bold = box.bold,
            .italic = box.italic,
            .letter_spacing = box.letter_spacing,
            .text_case = box.text_case};
}

/// ``spans`` (one logical line) as rows of words with their chords over them,
/// the chord row on top of each row's own line box (``wrap_chord_line``, as a
/// song's chord lines are). ``line_size`` is the style with the line's size:
/// chord rows have a fixed height, so no cell has another. Returns whether a
/// word is cut across rows.
[[nodiscard]] bool lay_out_chord_line(const OverlayBox& box,
                                      const model::RichLine& spans,
                                      const model::TextStyle& line_size,
                                      double line_height,
                                      double max_width,
                                      ITextMeasurer& measurer,
                                      double& y,
                                      OverlayLayout& out)
{
    const auto lyric = overlay_font(box, run_size_px(box, line_size));
    const auto chord = chord_font(lyric, box.chords);
    const auto wrapped = wrap_chord_line(parse_chord_line(model::format_inline_markup(spans)),
                                         lyric, box.chords, measurer, max_width);
    const auto& items = wrapped.line.items;

    const double lyric_h = line_box_height_px(lyric.size_px, line_height);
    const auto metrics = measurer.font_metrics(lyric);
    // The words' baseline in their own line box, the chord row not yet on top.
    const double lyric_baseline = baseline_in_line_box(lyric_h, metrics);
    const int chord_row = chord_row_px(measurer, lyric, box.chords);
    const double chord_baseline =
        lyric_baseline - metrics.cap_height + measurer.font_metrics(chord).cap_height;
    bool cuts_a_word = false;
    for (std::size_t r = 0; r < wrapped.rows.size(); ++r) {
        const auto [begin, end] = wrapped.rows[r];
        cuts_a_word = cuts_a_word || wrapped.continues_word(r);
        const auto placed =
            place_chord_items(std::span(items).subspan(begin, end - begin), lyric, chord, measurer);
        OverlayRow row;
        row.y = y;
        row.height = lyric_h + chord_row;
        row.overhang = std::max(0.0, lyric_baseline + metrics.descent - lyric_h);
        row.width = placed.width;
        const double baseline = lyric_baseline + chord_row;
        model::TextStyle last_style;
        for (std::size_t k = begin; k < end; ++k) {
            const auto& item = items[k];
            if (item.kind != ChordItemKind::Cell) {
                continue;
            }
            const double x = placed.x[k - begin];
            if (item.cell.chord && !item.cell.chord->empty()) {
                row.chords.push_back({*item.cell.chord, x, chord_baseline, chord.size_px});
            }
            if (!item.cell.syllable.empty()) {
                auto style = item.cell.style;
                style.size_pct = line_size.size_pct;
                style.size_px = line_size.size_px;
                style.baseline_rise_pct = 0;
                row.runs.push_back({item.cell.syllable, style, x, baseline});
                last_style = style;
            }
        }
        for (const double hx : placed.hyphens) {
            row.runs.push_back({"-", last_style, hx, baseline});
        }
        y += row.height;
        out.rows.push_back(std::move(row));
    }
    return cuts_a_word;
}

/// The mark a paragraph starts with: a disc, or its number.
[[nodiscard]] std::string bullet_text(canvas::Bullets bullets, std::size_t index)
{
    switch (bullets) {
    case canvas::Bullets::None:
        return {};
    case canvas::Bullets::Disc:
        return "\u2022";
    case canvas::Bullets::Number:
        return std::to_string(index + 1) + ".";
    }
    return {};
}

/// Whether ``word`` has a character of a script written without spaces between
/// words (Chinese, Japanese, Thai, ...), where a row may end inside it.
[[nodiscard]] bool breaks_anywhere(std::string_view word)
{
    constexpr std::pair<char32_t, char32_t> k_unspaced[] = {
        {0x0E00, 0x0EFF},    // Thai, Lao
        {0x1000, 0x109F},    // Myanmar
        {0x1780, 0x17FF},    // Khmer
        {0x2E80, 0x9FFF},    // kana, CJK
        {0xF900, 0xFAFF},    // CJK compatibility
        {0x20000, 0x3FFFF},  // CJK extensions
    };
    char32_t cp = 0;
    while (const std::size_t n = util::utf8_char(word, cp)) {
        if (std::ranges::any_of(k_unspaced, [cp](const auto& span) {
                return cp >= span.first && cp <= span.second;
            })) {
            return true;
        }
        word.remove_prefix(n);
    }
    return false;
}

/// Whether a word of ``words``, other than one of an unspaced script, is wider
/// than ``max_width``.
[[nodiscard]] bool has_word_wider_than(const StyledWords& words, const RunMeasurer& measure, double max_width)
{
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words.width(i, i + 1, measure) > max_width && !breaks_anywhere(words.plain(i))) {
            return true;
        }
    }
    return false;
}

/// How many columns ``box`` sets its words in: its paragraph's, 1 to
/// k_max_columns.
[[nodiscard]] int overlay_columns(const OverlayBox& box) noexcept
{
    return std::clamp(box.paragraph.columns, 1, k_max_columns);
}

/// ``out``'s rows, laid out at a column's width, flowed down the box's
/// columns in turn: a column takes rows while they fit the box's height (and
/// always one), the last takes the rest. Its height is the tallest column's.
void flow_into_columns(const OverlayBox& box, OverlayLayout& out)
{
    const int columns = overlay_columns(box);
    if (columns <= 1 || out.rows.empty()) {
        return;
    }
    const auto& para = box.paragraph;
    const double avail_h = box.h - para.margins.top - para.margins.bottom;
    const double step = overlay_column_width(box) + para.column_gap;
    int column = 0;
    int in_column = 0;
    double top = out.rows.front().y;
    double height = 0.0;
    for (auto& row : out.rows) {
        if (in_column > 0 && column + 1 < columns && row.y + row.height - top > avail_h) {
            ++column;
            in_column = 0;
            top = row.y;
        }
        row.y -= top;
        row.x = column * step;
        ++in_column;
        height = std::max(height, row.y + row.height);
    }
    out.height = height;
}

/// Give ``row`` the height of ``pieces`` in the box's font at the largest size
/// among them, as in a song's box. Returns their baseline in it.
[[nodiscard]] double set_row_height(OverlayRow& row, const OverlayBox& box, const model::RichLine& pieces,
                                    double line_height, ITextMeasurer& measurer)
{
    double size = 1.0;
    for (const auto& piece : pieces) {
        size = std::max(size, run_size_px(box, piece.style));
    }
    row.height = line_box_height_px(size, line_height);
    const auto metrics = measurer.font_metrics(overlay_font(box, size));
    const double baseline = baseline_in_line_box(row.height, metrics);
    row.overhang = std::max(0.0, baseline + metrics.descent - row.height);
    return baseline;
}

/// Add ``pieces`` at the end of ``row``, on one baseline.
void add_runs(OverlayRow& row, const OverlayBox& box, const model::RichLine& pieces, double baseline,
              const RunMeasurer& measure)
{
    for (const auto& piece : pieces) {
        const double rise = box.font_size * (std::max(0, piece.style.baseline_rise_pct) / 100.0);
        row.runs.push_back({piece.text, piece.style, row.width, baseline - rise});
        row.width += measure(piece.text, piece.style);
    }
}

/// ``box`` laid out at its own size. With ``cuts_a_word``, it stops at the
/// first word cut across rows and sets that.
[[nodiscard]] OverlayLayout lay_out_overlay_as_is(const OverlayBox& box,
                                                  ITextMeasurer& measurer,
                                                  bool* cuts_a_word = nullptr)
{
    OverlayLayout out;
    if (box.lines.empty() || box.w <= 0 || box.h <= 0) {
        return out;
    }
    const double box_line_height = box.line_height > 0 ? box.line_height : canvas::k_default_line_height;
    const double line_gap = overlay_line_gap_px(box);
    const auto& para = box.paragraph;
    // Box bold and italic are already on the runs (``styled_line``).
    auto base = overlay_font(box, box.font_size);
    base.bold = false;
    base.italic = false;
    const auto measure = bind_run_measurer(measurer, base);
    const double max_width = overlay_column_width(box);

    double y = 0.0;
    std::size_t numbered = 0;
    double after_previous = 0.0;
    for (std::size_t li = 0; li < box.lines.size(); ++li) {
        const auto& line = box.lines[li];
        // What this paragraph sets for itself, else the box's.
        const model::LineFormat format = line.empty() ? model::LineFormat{} : line.front().style.line;
        const auto own = [&](int pct, double box_value) {
            return pct >= 0 ? box.font_size * pct / 100.0 : std::max(0.0, box_value);
        };
        const double line_height = format.line_pct > 0 ? format.line_pct / 100.0 : box_line_height;
        const double indent = own(format.indent_pct, para.indent);
        if (li > 0) {
            y += line_gap + after_previous + own(format.before_pct, para.space_before);
            if (li < box.gaps_above.size()) {
                y += box.gaps_above[li];
            }
        }
        after_previous = own(format.after_pct, para.space_after);
        model::RichLine spans = line;
        std::erase_if(spans, [](const model::TextSpan& span) { return span.text.empty(); });

        // A chord line keeps the margins; a bullet or an indent is not for a
        // line with chords over it.
        if (box.show_chords && has_chords(model::plain_text(spans))) {
            const std::size_t first_row = out.rows.size();
            const bool cut = lay_out_chord_line(box, spans, spans.front().style, line_height,
                                                max_width, measurer, y, out);
            if (cuts_a_word != nullptr && cut) {
                *cuts_a_word = true;
                return out;
            }
            for (std::size_t r = first_row; r < out.rows.size(); ++r) {
                out.rows[r].align = format.align;
            }
            continue;
        }
        const auto words = StyledWords::spans(spans);
        if (words.empty()) {
            OverlayRow row;
            row.y = y;
            row.align = format.align;
            row.height = line_box_height_px(
                run_size_px(box, line.empty() ? model::TextStyle{} : line.front().style), line_height);
            y += row.height;
            out.rows.push_back(std::move(row));
            continue;
        }
        // A bullet hangs: the mark at the indent, every row of the paragraph
        // starting after it. Numbers count the paragraphs that get one.
        const std::string mark = bullet_text(para.bullets, numbered);
        if (!mark.empty()) {
            ++numbered;
        }
        model::TextStyle mark_style = spans.front().style;
        mark_style.baseline_rise_pct = 0;
        const double hang = mark.empty()
            ? 0.0
            : measure(mark, mark_style) + run_size_px(box, mark_style) * 0.4;
        const double first_offset = indent + hang;
        const double row_width = std::max(1.0, max_width - hang);
        const double first_width = std::max(1.0, max_width - first_offset);
        if (cuts_a_word != nullptr
            && has_word_wider_than(words, measure, std::min(row_width, first_width))) {
            *cuts_a_word = true;
            return out;
        }
        const auto rows =
            wrap_styled_rows(words, {0, words.size()}, measure, row_width, first_width);
        for (std::size_t ri = 0; ri < rows.size(); ++ri) {
            const auto& pieces = rows[ri];
            OverlayRow row;
            row.y = y;
            row.align = format.align;
            const double baseline = set_row_height(row, box, pieces, line_height, measurer);
            row.width = ri == 0 ? first_offset : hang;
            row.runs.reserve(pieces.size() + 1);
            if (ri == 0 && !mark.empty()) {
                row.runs.push_back({mark, mark_style, indent, baseline});
            }
            add_runs(row, box, pieces, baseline, measure);
            y += row.height;
            out.rows.push_back(std::move(row));
        }
    }
    out.height = y;
    flow_into_columns(box, out);
    return out;
}

[[nodiscard]] OverlayBox scaled_box(const OverlayBox& box, double scale)
{
    OverlayBox copy = box;
    copy.font_size = scaled_font_size(box.font_size, scale);
    copy.letter_spacing = box.letter_spacing * scale;
    for (auto& line : copy.lines) {
        for (auto& span : line) {
            if (span.style.size_px > 0.0) {
                span.style.size_px *= scale;
            }
        }
    }
    return copy;
}

/// ``box``'s type grown to the largest whole-pixel size whose rows, and any
/// type reaching below them past the bottom margin, are no higher than
/// ``avail_h``, with no word cut across them. ``laid`` is the box at its own
/// size, which fits. The size is doubled until one does not fit, then the gap
/// below that one is halved.
[[nodiscard]] OverlayLayout grow_to_fit(const OverlayBox& box,
                                        OverlayLayout laid,
                                        double avail_h,
                                        ITextMeasurer& measurer)
{
    const double margin = box.paragraph.margins.bottom;
    int fits = box.font_size;
    int too_big = geom::k_max_canvas.height + 1;
    while (too_big - fits > 1) {
        const int size = std::min(fits * 2, fits + (too_big - fits) / 2);
        const double scale = static_cast<double>(size) / box.font_size;
        bool cuts_a_word = false;
        OverlayLayout larger = lay_out_overlay_as_is(scaled_box(box, scale), measurer, &cuts_a_word);
        for (const auto& row : larger.rows) {
            larger.height = std::max(larger.height, row.y + row.height + row.overhang - margin);
        }
        if (cuts_a_word || larger.height > avail_h) {
            too_big = size;
            continue;
        }
        fits = size;
        laid = std::move(larger);
        laid.font_scale = scale;
    }
    return laid;
}

/// The widest piece a row that scrolls sideways is cut into: paint keeps a
/// picture of each piece, and draws only those in the box.
constexpr double k_scroll_piece_px = 1000.0;

/// ``box``'s lines on one row, its separator between them, cut into pieces side
/// by side: each an ``OverlayRow`` with its place in ``x``.
[[nodiscard]] OverlayLayout lay_out_in_a_row(const OverlayBox& box, ITextMeasurer& measurer)
{
    OverlayLayout out;
    if (box.w <= 0 || box.h <= 0) {
        return out;
    }
    model::RichLine joined;
    for (const auto& line : box.lines) {
        if (util::trim_view(model::plain_text(line)).empty()) {
            continue;
        }
        if (!joined.empty()) {
            model::append_styled(joined, styled_line({{box.scroll.separator, {}}}, box.bold,
                                                     box.italic, false));
        }
        model::append_styled(joined, line);
    }
    auto base = overlay_font(box, box.font_size);
    base.bold = false;
    base.italic = false;
    const auto measure = bind_run_measurer(measurer, base);
    const auto typed = StyledWords::spans(joined);
    const auto words = typed.cut(measure, k_scroll_piece_px, {0, typed.size()});
    const double line_height = box.line_height > 0 ? box.line_height : canvas::k_default_line_height;

    double across = 0.0;
    for (const auto& [begin, end] :
         wrap_word_runs(words, 0, words.size(), measure, k_scroll_piece_px)) {
        // The space after its last word is its own, so an underline goes on.
        model::RichLine pieces;
        for (std::size_t i = begin; i < end; ++i) {
            model::append_styled(pieces, words.pieces(i));
            if (i + 1 < words.size()) {
                model::append_styled(pieces, words.gap_before(i + 1));
            }
        }
        OverlayRow row;
        row.x = across;
        add_runs(row, box, pieces, set_row_height(row, box, joined, line_height, measurer), measure);
        across += row.width;
        out.height = row.height;
        out.rows.push_back(std::move(row));
    }
    if (QString::fromStdString(model::plain_text(joined)).isRightToLeft()) {
        for (auto& row : out.rows) {
            row.x = across - row.x - row.width;
        }
    }
    return out;
}

}  // namespace

double overlay_column_width(const OverlayBox& box) noexcept
{
    const auto& para = box.paragraph;
    const double inner = box.w - para.margins.left - para.margins.right;
    const int columns = overlay_columns(box);
    const double gaps = para.column_gap * (columns - 1);
    return std::max(1.0, (inner - gaps) / columns);
}

double overlay_line_gap_px(const OverlayBox& box) noexcept
{
    return box.line_gap > 0 ? (static_cast<double>(box.line_gap) / 100.0) * box.font_size : 0.0;
}

OverlayLayout lay_out_overlay(const OverlayBox& box, ITextMeasurer& measurer)
{
    if (box.scroll.on) {
        if (box.scroll.sideways()) {
            return lay_out_in_a_row(box, measurer);
        }
        // As long as it is: nothing to fit it to.
        OverlayBox column = box;
        column.paragraph.columns = 1;
        return lay_out_overlay_as_is(column, measurer);
    }
    OverlayLayout out = lay_out_overlay_as_is(box, measurer);
    if (out.rows.empty() || box.font_size <= 0) {
        return out;
    }
    const auto& margins = box.paragraph.margins;
    const double avail_h = box.h - margins.top - margins.bottom;
    if (out.height <= avail_h) {
        return box.paragraph.grow_to_fit ? grow_to_fit(box, std::move(out), avail_h, measurer) : out;
    }
    if (!box.paragraph.shrink_to_fit) {
        return out;
    }
    // Shrink to fit: the largest of the type's steps (``shrink_scales``)
    // whose rows fit the box's height, the margins taken out, else the
    // smallest. The scale reported is the one the rounded size came out at.
    const auto scales = shrink_scales(box.font_size);
    if (scales.empty()) {
        return out;
    }
    return shrink_to_fit(
        scales,
        [&](double scale) {
            const OverlayBox smaller = scaled_box(box, scale);
            OverlayLayout laid = lay_out_overlay_as_is(smaller, measurer);
            laid.font_scale = static_cast<double>(smaller.font_size) / box.font_size;
            return laid;
        },
        [avail_h](const OverlayLayout& laid) { return laid.height <= avail_h; });
}

}  // namespace seventhslide::layout
