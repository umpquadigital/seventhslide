// Song sheets as a PDF (see the header).

#include "song_sheet_pdf.hpp"

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/util/strings.hpp>

#include <QLocale>
#include <QMarginsF>
#include <QPainter>
#include <QPdfWriter>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

/// The PDF is laid out at ten device units to the point, so text is measured
/// at ten times its size and its widths stay exact.
constexpr int k_resolution = 720;
constexpr double k_units_per_point = 10.0;

[[nodiscard]] constexpr double pt(double points) noexcept
{
    return points * k_units_per_point;
}

constexpr std::string_view k_family = "Open Sans";

// The page, in points.
constexpr double k_margin_side = 40.0;
constexpr double k_margin_top = 36.0;
constexpr double k_margin_bottom = 36.0;
/// How far the words sit in from the section headings.
constexpr double k_indent = 24.0;
/// Below the title block, after each section, and above the footer.
constexpr double k_after_header = 18.0;
constexpr double k_after_section = 16.0;
constexpr double k_after_heading = 5.0;
constexpr double k_after_page_head = 14.0;
constexpr double k_before_footer = 16.0;
/// Below a row of words, and below a row of chords over words.
constexpr double k_row_gap = 1.0;
constexpr double k_chord_row_gap = 3.0;

// Type sizes, in points.
constexpr double k_title_size = 16.0;
constexpr double k_credits_size = 7.0;
constexpr double k_key_size = 7.5;
constexpr double k_heading_size = 10.5;
constexpr double k_lyric_size = 11.0;
constexpr double k_footer_size = 7.0;
constexpr double k_page_head_size = 9.0;
/// Chords against the words; a chord's raised part against the chord, and
/// how far up it sits, as a part of the chord's size.
constexpr int k_chord_size_pct = 95;
constexpr double k_raised_scale = 0.68;
constexpr double k_raised_rise = 0.36;
/// Room between one chord and the next, beyond a space, so the chords over a
/// line stand apart and open up the words under them as a printed sheet does.
constexpr double k_chord_room = 12.0;

[[nodiscard]] layout::FontStyle sheet_font(double points, bool bold)
{
    layout::FontStyle style;
    style.family = std::string(k_family);
    style.size_px = pt(points);
    style.bold = bold;
    return style;
}

[[nodiscard]] QString text_of(std::string_view text)
{
    return QString::fromUtf8(text);
}

/// The sheet's measurer: a chord is as wide as it is painted, its raised
/// part smaller (``build::sheet_chord_parts``), and the gap after one (a
/// space in the chord font, as ``layout::place_chord_items`` measures it)
/// ``k_chord_room`` wider; everything else as measured.
class SheetMeasurer final : public layout::ITextMeasurer {
public:
    SheetMeasurer(layout::QtTextMeasurer& inner, layout::FontStyle chord, layout::FontStyle raised)
        : inner_(inner)
        , chord_(std::move(chord))
        , raised_(std::move(raised))
    {
    }

    [[nodiscard]] double measure_width(std::string_view text, const layout::FontStyle& style) override
    {
        if (style != chord_) {
            return inner_.measure_width(text, style);
        }
        if (text == " ") {
            return inner_.measure_width(text, chord_) + pt(k_chord_room);
        }
        const auto parts = build::sheet_chord_parts(text);
        return inner_.measure_width(parts.base, chord_) + inner_.measure_width(parts.raised, raised_)
               + inner_.measure_width(parts.bass, chord_);
    }

    [[nodiscard]] int line_height_px(const layout::FontStyle& style) const override
    {
        return inner_.line_height_px(style);
    }

    [[nodiscard]] layout::FontMetrics font_metrics(const layout::FontStyle& style) override
    {
        return inner_.font_metrics(style);
    }

private:
    layout::QtTextMeasurer& inner_;
    layout::FontStyle chord_;
    layout::FontStyle raised_;
};

/// One printed row of a line: its items, where each sits, and whether it
/// has a row of chords over it.
struct Row {
    layout::ChordLine items;
    layout::ChordPlacement place;
    bool chords = false;
};

class SheetPainter {
public:
    SheetPainter(QPainter& painter, QPdfWriter& writer, layout::QtTextMeasurer& measurer)
        : painter_(painter)
        , writer_(writer)
        , inner_(measurer)
        , faces_(measurer.faces())
        , measure_(measurer,
                   layout::chord_font(lyric_, chord_style()),
                   raised_font(layout::chord_font(lyric_, chord_style())))
        , chord_(layout::chord_font(lyric_, chord_style()))
        , raised_(raised_font(chord_))
        , page_w_(writer.width())
        , page_h_(writer.height())
    {
    }

    /// Paint ``sheet`` from the top of the current page.
    void song(const build::SongSheet& sheet)
    {
        title_ = sheet.title;
        page_ = 1;
        y_ = pt(k_margin_top);
        header(sheet);
        for (const auto& section : sheet.sections) {
            paint_section(section);
        }
        footer(sheet);
    }

    void next_page() { writer_.newPage(); }

private:
    [[nodiscard]] static layout::ChordStyle chord_style()
    {
        layout::ChordStyle style;
        style.size_pct = k_chord_size_pct;
        return style;
    }

    [[nodiscard]] static layout::FontStyle raised_font(layout::FontStyle chord)
    {
        chord.size_px *= k_raised_scale;
        return chord;
    }

    [[nodiscard]] double left() const noexcept { return pt(k_margin_side); }
    [[nodiscard]] double right() const noexcept { return page_w_ - pt(k_margin_side); }
    [[nodiscard]] double bottom() const noexcept { return page_h_ - pt(k_margin_bottom); }
    [[nodiscard]] double words_left() const noexcept { return left() + pt(k_indent); }

    [[nodiscard]] layout::FontMetrics metrics(const layout::FontStyle& style)
    {
        return measure_.font_metrics(style);
    }

    [[nodiscard]] double width(std::string_view text, const layout::FontStyle& style)
    {
        return measure_.measure_width(text, style);
    }

    void text(const layout::FontStyle& style, double x, double baseline, std::string_view text)
    {
        if (text.empty()) {
            return;
        }
        painter_.setFont(faces_.resolve(style).font);
        painter_.drawText(QPointF(x, baseline), text_of(text));
    }

    /// A line of ``style`` at the cursor, from ``x``; the cursor moves below it.
    void line(const layout::FontStyle& style, double x, std::string_view content)
    {
        const auto m = metrics(style);
        text(style, x, y_ + m.ascent, content);
        y_ += m.height;
    }

    /// ``content`` in ``style`` as the rows it wraps to across the page.
    [[nodiscard]] std::vector<std::string> wrapped(const layout::FontStyle& style, std::string_view content)
    {
        return layout::wrap_plain_text_to_width(content, layout::bind_measurer(measure_, style), right() - left());
    }

    /// ``content`` wrapped across the page from its left, at the cursor.
    void paragraph(const layout::FontStyle& style, std::string_view content)
    {
        for (const auto& row : wrapped(style, content)) {
            line(style, left(), row);
        }
    }

    void header(const build::SongSheet& sheet)
    {
        paragraph(title_font_, sheet.title);
        if (!sheet.credits.empty()) {
            paragraph(credits_font_, sheet.credits);
        }
        if (!sheet.key_line.empty()) {
            line(key_font_, left(), sheet.key_line);
        }
        y_ += pt(k_after_header);
    }

    /// How far down a page after a song's first its words start.
    [[nodiscard]] double continued_top()
    {
        return pt(k_margin_top) + metrics(page_head_font_).height + pt(k_after_page_head);
    }

    /// A new page for more of the song, headed with its title and number.
    void continue_on_new_page()
    {
        writer_.newPage();
        ++page_;
        y_ = pt(k_margin_top);
        // A title too long for the line is cut short.
        const auto number = " - " + std::to_string(page_);
        const auto room = right() - left() - width("… " + number, page_head_font_);
        auto head = title_ + number;
        if (width(head, page_head_font_) > right() - left()) {
            const auto pieces = layout::cut_text_to_width(title_, layout::bind_measurer(measure_, page_head_font_),
                                                          std::max(room, 0.0));
            head = (pieces.empty() ? std::string() : util::trim(pieces.front())) + "…" + number;
        }
        const auto m = metrics(page_head_font_);
        text(page_head_font_, std::max(left(), right() - width(head, page_head_font_)), y_ + m.ascent, head);
        y_ = continued_top();
    }

    [[nodiscard]] double row_height(const Row& row)
    {
        const auto words = metrics(lyric_).height;
        if (!row.chords) {
            return words + pt(k_row_gap);
        }
        const auto chord = metrics(chord_);
        return chord.ascent + chord.descent * 0.5 + words + pt(k_chord_row_gap);
    }

    [[nodiscard]] std::vector<Row> rows_of(const build::SheetSection& section)
    {
        std::vector<Row> rows;
        const double room = right() - words_left();
        for (const auto& line : section.lines) {
            auto wrapped = layout::wrap_chord_line(line, lyric_, chord_style(), measure_, room);
            if (wrapped.rows.empty()) {
                wrapped.line = line;
                wrapped.rows.push_back({0, line.items.size()});
            }
            for (const auto& run : wrapped.rows) {
                Row row;
                row.items = layout::chord_line_part(wrapped.line, run);
                row.place = layout::place_chord_items(row.items.items, lyric_, chord_, measure_);
                for (const auto& item : row.items.items) {
                    if (item.kind == layout::ChordItemKind::Cell && item.cell.chord && !item.cell.chord->empty()) {
                        row.chords = true;
                    }
                }
                rows.push_back(std::move(row));
            }
        }
        return rows;
    }

    void paint_section(const build::SheetSection& section)
    {
        const auto rows = rows_of(section);
        const auto heading = metrics(heading_font_).height + pt(k_after_heading);
        double height = heading;
        for (const auto& row : rows) {
            height += row_height(row);
        }
        // A section that fits on a page is kept on one.
        const double page_room = bottom() - continued_top();
        if (y_ + height > bottom() && height <= page_room) {
            continue_on_new_page();
        }
        // Its heading stays with its first row.
        const double first_row = rows.empty() ? 0.0 : row_height(rows.front());
        if (y_ + heading + first_row > bottom()) {
            continue_on_new_page();
        }
        // Upper case beyond ASCII (BRÜCKE), which core leaves as written.
        line(heading_font_, left(), QString::fromStdString(section.heading).toUpper().toStdString());
        y_ += pt(k_after_heading);
        for (const auto& row : rows) {
            const auto h = row_height(row);
            if (y_ + h > bottom()) {
                continue_on_new_page();
            }
            paint_row(row, y_);
            y_ += h;
        }
        y_ += pt(k_after_section);
    }

    void paint_chord(std::string_view label, double x, double baseline)
    {
        const auto parts = build::sheet_chord_parts(label);
        text(chord_, x, baseline, parts.base);
        x += inner_.measure_width(parts.base, chord_);
        if (!parts.raised.empty()) {
            text(raised_, x, baseline - chord_.size_px * k_raised_rise, parts.raised);
            x += inner_.measure_width(parts.raised, raised_);
        }
        text(chord_, x, baseline, parts.bass);
    }

    void paint_row(const Row& row, double top)
    {
        const auto words = metrics(lyric_);
        double words_baseline = top + words.ascent;
        double chord_baseline = 0.0;
        if (row.chords) {
            const auto chord = metrics(chord_);
            chord_baseline = top + chord.ascent;
            words_baseline += chord.ascent + chord.descent * 0.5;
        }
        const double x0 = words_left();
        for (std::size_t i = 0; i < row.items.items.size(); ++i) {
            const auto& item = row.items.items[i];
            if (item.kind != layout::ChordItemKind::Cell) {
                continue;
            }
            const double x = x0 + row.place.x[i];
            // In the font it was measured in (``layout::place_chord_items``).
            auto cell_style = item.cell.style;
            cell_style.size_pct = 100;
            text(layout::span_font_style(lyric_, cell_style), x, words_baseline, item.cell.syllable);
            if (row.chords && item.cell.chord && !item.cell.chord->empty()) {
                paint_chord(*item.cell.chord, x, chord_baseline);
            }
        }
        for (const double hyphen : row.place.hyphens) {
            text(lyric_, x0 + hyphen, words_baseline, "-");
        }
    }

    /// The song's footer at the foot of its last page, or on a page of its
    /// own when there is no room left there. Each line is centred, wrapped
    /// where it is too long; the song's CCLI number is bold.
    void footer(const build::SongSheet& sheet)
    {
        std::vector<std::pair<const layout::FontStyle*, std::string>> rows;
        double height = 0.0;
        for (std::size_t i = 0; i < sheet.footer.size(); ++i) {
            const auto* style = i == 0 && sheet.footer_numbered ? &footer_bold_ : &footer_font_;
            for (auto& row : wrapped(*style, sheet.footer[i])) {
                height += metrics(*style).height;
                rows.emplace_back(style, std::move(row));
            }
        }
        if (rows.empty()) {
            return;
        }
        if (y_ + pt(k_before_footer) + height > bottom()) {
            continue_on_new_page();
        } else {
            y_ = bottom() - height;
        }
        for (const auto& [style, row] : rows) {
            line(*style, (left() + right() - width(row, *style)) / 2.0, row);
        }
    }

    QPainter& painter_;
    QPdfWriter& writer_;
    /// Measures what is painted as it is: a chord's parts, unpadded.
    layout::QtTextMeasurer& inner_;
    const layout::QtFontFaces& faces_;

    const layout::FontStyle lyric_ = sheet_font(k_lyric_size, false);
    const layout::FontStyle title_font_ = sheet_font(k_title_size, true);
    const layout::FontStyle credits_font_ = sheet_font(k_credits_size, false);
    const layout::FontStyle key_font_ = sheet_font(k_key_size, true);
    const layout::FontStyle heading_font_ = sheet_font(k_heading_size, true);
    const layout::FontStyle footer_font_ = sheet_font(k_footer_size, false);
    const layout::FontStyle footer_bold_ = sheet_font(k_footer_size, true);
    const layout::FontStyle page_head_font_ = sheet_font(k_page_head_size, false);
    SheetMeasurer measure_;
    const layout::FontStyle chord_;
    const layout::FontStyle raised_;

    const double page_w_;
    const double page_h_;
    std::string title_;
    int page_ = 1;
    double y_ = 0.0;
};

}  // namespace

QPageSize local_paper_size()
{
    // Where Letter is the paper sold (CLDR's paper sizes); everywhere else A4.
    static constexpr QLocale::Territory k_letter[] = {
        QLocale::UnitedStates, QLocale::Canada,   QLocale::Mexico,     QLocale::Philippines, QLocale::Chile,
        QLocale::Colombia,     QLocale::Venezuela, QLocale::CostaRica, QLocale::Guatemala,   QLocale::Panama,
        QLocale::Nicaragua,    QLocale::ElSalvador, QLocale::Belize,   QLocale::PuertoRico,
    };
    const auto here = QLocale::system().territory();
    return QPageSize(std::ranges::find(k_letter, here) != std::end(k_letter) ? QPageSize::Letter : QPageSize::A4);
}

bool write_song_sheets_pdf(QIODevice& out,
                           const std::vector<build::SongSheet>& sheets,
                           layout::QtTextMeasurer& measurer,
                           const QPageSize& paper,
                           const QString& title,
                           const std::function<bool(std::size_t)>& song_done)
{
    QPdfWriter writer(&out);
    writer.setResolution(k_resolution);
    writer.setPageSize(paper);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setTitle(title);
    writer.setCreator(QStringLiteral("SeventhSlide"));

    QPainter painter;
    if (!painter.begin(&writer)) {
        return false;
    }
    painter.setPen(Qt::black);
    SheetPainter sheet_painter(painter, writer, measurer);
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        if (i > 0) {
            sheet_painter.next_page();
        }
        sheet_painter.song(sheets[i]);
        if (song_done && !song_done(i + 1)) {
            painter.end();
            return false;
        }
    }
    return painter.end();
}

}  // namespace seventhslide::app
