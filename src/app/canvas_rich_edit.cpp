#include "canvas_rich_edit.hpp"

#include "font_controller.hpp"
#include "text_offsets.hpp"

#include <seventhslide/layout/editor_html.hpp>
#include <seventhslide/model/rich_text.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app {
namespace {

/// ``lines`` with no byte order mark at the start of a run: QString drops one,
/// and the places in the text are QString's.
[[nodiscard]] std::vector<model::RichLine> without_marks(std::vector<model::RichLine> lines)
{
    constexpr std::string_view mark = "\xEF\xBB\xBF";
    for (auto& line : lines) {
        for (auto& run : line) {
            while (run.text.starts_with(mark)) {
                run.text.erase(0, mark.size());
            }
        }
    }
    return lines;
}

/// A box's type as both editors hand it over (camelCase, the way QML names
/// it): fontSize, fontColor, fontFamily, lineHeight, letterSpacing, lineGap.
/// A key left out takes the canvas default; ``editor_html`` settles a value
/// it cannot use.
[[nodiscard]] layout::EditorHtmlOptions html_opts(const QVariantMap& box, qreal scale)
{
    layout::EditorHtmlOptions opts;
    opts.font_size = box.value(QStringLiteral("fontSize"), canvas::k_default_font_size).toInt();
    opts.color = box.value(QStringLiteral("fontColor")).toString().toStdString();
    opts.family = box.value(QStringLiteral("fontFamily")).toString().toStdString();
    opts.stage_scale = scale;
    opts.line_height =
        box.value(QStringLiteral("lineHeight"), canvas::k_default_line_height).toDouble();
    opts.letter_spacing = box.value(QStringLiteral("letterSpacing"), 0).toDouble();
    opts.line_gap = box.value(QStringLiteral("lineGap"), 0).toInt();
    return opts;
}

} // namespace

model::SpanAttrs span_attrs_from_qml(const QVariantMap& m)
{
    model::SpanAttrs a;
    if (m.contains(QStringLiteral("scalePct"))) {
        a.size_pct = m.value(QStringLiteral("scalePct")).toInt();
    }
    if (m.contains(QStringLiteral("bold"))) {
        a.bold = m.value(QStringLiteral("bold")).toBool();
    }
    if (m.contains(QStringLiteral("italic"))) {
        a.italic = m.value(QStringLiteral("italic")).toBool();
    }
    if (m.contains(QStringLiteral("underline"))) {
        a.underline = m.value(QStringLiteral("underline")).toBool();
    }
    if (m.contains(QStringLiteral("color"))) {
        a.color = m.value(QStringLiteral("color")).toString().toStdString();
    }
    if (m.contains(QStringLiteral("fontFamily"))) {
        a.font_family = m.value(QStringLiteral("fontFamily")).toString().toStdString();
    }
    if (m.contains(QStringLiteral("baselineRise"))) {
        a.baseline_rise_pct = m.value(QStringLiteral("baselineRise")).toInt();
    }
    return a;
}

CanvasRichEdit::CanvasRichEdit(QObject* parent)
    : QObject(parent)
{
}

void CanvasRichEdit::set_lines(std::vector<model::RichLine> lines)
{
    lines = without_marks(std::move(lines));
    if (lines_ == lines) {
        return;
    }
    lines_ = std::move(lines);
    emit linesChanged();
}

QString CanvasRichEdit::plain() const
{
    return QString::fromStdString(model::plain_text_lines(lines_));
}

void CanvasRichEdit::loadMarkup(const QString& text, bool bold, bool italic, bool underline)
{
    set_lines(model::parse_editor_lines(text.toStdString(), bold, italic, underline));
}

void CanvasRichEdit::reconcile(const QString& plain)
{
    set_lines(model::reconcile_rich_lines(lines_, plain.toStdString()));
}

bool CanvasRichEdit::applySelection(int start, int end, const QVariantMap& attrs)
{
    if (start == end) {
        return false;
    }
    const QString draft = plain();
    const int n = static_cast<int>(draft.size());
    const int a = std::clamp(std::min(start, end), 0, n);
    const int b = std::clamp(std::max(start, end), a, n);
    set_lines(model::apply_attrs_to_selection(lines_, utf8_offset(draft, a), utf8_offset(draft, b),
                                              span_attrs_from_qml(attrs)));
    return true;
}

void CanvasRichEdit::applyAll(const QVariantMap& attrs)
{
    set_lines(model::apply_attrs_to_all(lines_, span_attrs_from_qml(attrs)));
}

void CanvasRichEdit::applyParagraph(int start, int end, const QVariantMap& attrs, int boxFontSize)
{
    const QString draft = plain();
    const int n = static_cast<int>(draft.size());
    const int a = std::clamp(std::min(start, end), 0, n);
    const int b = std::clamp(std::max(start, end), a, n);
    const double fs = std::max(8, boxFontSize);
    // ``key`` as a percent of ``whole``, held to what a paragraph keeps.
    const auto pct_of = [&](const QString& key, double whole) -> std::optional<int> {
        if (!attrs.contains(key)) {
            return std::nullopt;
        }
        const double pct = std::max(0.0, attrs.value(key).toDouble()) / whole * 100.0;
        return static_cast<int>(std::lround(std::min<double>(pct, model::k_max_line_format_pct)));
    };
    model::LineFormatAttrs format;
    if (attrs.contains(QStringLiteral("align"))) {
        format.align = attrs.value(QStringLiteral("align")).toString().toStdString();
    }
    format.before_pct = pct_of(QStringLiteral("before"), fs);
    format.after_pct = pct_of(QStringLiteral("after"), fs);
    format.indent_pct = pct_of(QStringLiteral("indent"), fs);
    format.line_pct = pct_of(QStringLiteral("lineHeight"), 1.0);
    set_lines(model::apply_line_format(lines_, utf8_offset(draft, a), utf8_offset(draft, b), format));
}

QVariantMap CanvasRichEdit::styleAt(int offset, int boxFontSize, const QString& defaultColor,
                                    const QString& defaultFamily) const
{
    const auto at = utf8_offset(plain(), offset);
    const auto st = model::style_at_offset(lines_, at);
    const int fs = std::max(8, boxFontSize);
    QVariantMap m;
    m.insert(QStringLiteral("size"),
             std::max(8, static_cast<int>(std::lround(
                             static_cast<double>(fs) * (st.size_pct / 100.0)))));
    m.insert(QStringLiteral("bold"), st.bold);
    m.insert(QStringLiteral("italic"), st.italic);
    m.insert(QStringLiteral("underline"), st.underline);
    m.insert(QStringLiteral("color"),
             st.color.empty() ? defaultColor : QString::fromStdString(st.color));
    m.insert(QStringLiteral("family"),
             st.font_family.empty() ? defaultFamily : QString::fromStdString(st.font_family));
    m.insert(QStringLiteral("baselineRise"), st.baseline_rise_pct);
    // The paragraph's own settings; "" or -1 where it goes by the box.
    const auto format = model::line_format_at_offset(lines_, at);
    const auto px_of = [fs](int pct) { return pct < 0 ? -1.0 : pct * fs / 100.0; };
    m.insert(QStringLiteral("align"), QString::fromStdString(format.align));
    m.insert(QStringLiteral("before"), px_of(format.before_pct));
    m.insert(QStringLiteral("after"), px_of(format.after_pct));
    m.insert(QStringLiteral("indent"), px_of(format.indent_pct));
    m.insert(QStringLiteral("lineHeight"), format.line_pct > 0 ? format.line_pct / 100.0 : -1.0);
    return m;
}

QString CanvasRichEdit::html(const QVariantMap& box, qreal scale) const
{
    return html_of(lines_, box, scale);
}

QString CanvasRichEdit::htmlFor(const QString& text, bool bold, bool italic, bool underline,
                                const QVariantMap& box, qreal scale) const
{
    return html_of(without_marks(model::parse_editor_lines(text.toStdString(), bold, italic, underline)), box,
                   scale);
}

QString CanvasRichEdit::html_of(const std::vector<model::RichLine>& lines, const QVariantMap& box,
                                qreal scale) const
{
    auto opts = html_opts(box, scale);
    if (fonts_ != nullptr) {
        // Only what the view draws: the text keeps the family it names.
        opts.painted_family = [fonts = fonts_](const std::string& family) {
            return fonts->painted(QString::fromStdString(family)).toStdString();
        };
    }
    return QString::fromStdString(layout::editor_html(lines, opts));
}

QString CanvasRichEdit::markup() const
{
    return QString::fromStdString(model::format_markup_lines(lines_));
}

QVariantMap CanvasRichEdit::objectFlags() const
{
    const auto formatted = model::format_editor_object(lines_);
    QVariantMap m;
    m.insert(QStringLiteral("text"), QString::fromStdString(formatted.text));
    m.insert(QStringLiteral("bold"), formatted.bold);
    m.insert(QStringLiteral("italic"), formatted.italic);
    m.insert(QStringLiteral("underline"), formatted.underline);
    m.insert(QStringLiteral("mixed"), formatted.mixed);
    return m;
}

} // namespace seventhslide::app
