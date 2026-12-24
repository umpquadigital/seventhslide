#include "overlay_text_item.hpp"

#include "preview_resources.hpp"
#include "qvariant_json.hpp"
#include "session_facade.hpp"

#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/render/paint_context.hpp>
#include <seventhslide/render/text_painter.hpp>

#include <QPainter>

#include <algorithm>
#include <string>

namespace seventhslide::app {

OverlayTextItem::OverlayTextItem(QQuickItem* parent)
    : SessionBoundPaintedItem(parent)
{
    setAntialiasing(true);
    connect(this, &OverlayTextItem::textChanged, this, [this] { update(); });
    connect(this, &QQuickItem::widthChanged, this, [this] { update(); });
    connect(this, &QQuickItem::heightChanged, this, [this] { update(); });
}

void OverlayTextItem::paint(QPainter* painter)
{
    SessionFacade* facade = session();
    const double scale = design_scale_ > 0 ? design_scale_ : 1.0;
    const auto value = [this](const char* key) { return object_.value(QLatin1StringView(key)); };
    const auto text = [&value](const char* key) { return value(key).toString().toStdString(); };
    const std::string markup = text("text");
    if (facade == nullptr || markup.empty() || width() <= 0 || height() <= 0) {
        return;
    }
    auto& measurer = facade->previews().measurer();

    const double pad = std::max(0.0, padding_);
    layout::OverlayBox box;
    box.x = pad / scale;
    box.y = pad / scale;
    box.w = (width() - 2 * pad) / scale;
    box.h = (height() - 2 * pad) / scale;
    // The library's name: the painter finds the font by it, not by the name
    // Qt gave the file.
    box.font_family = text("font_family");
    box.font_size = std::max(1, value("font_size").toInt());
    box.font_color = text("font_color");
    box.bold = value("bold").toBool();
    box.italic = value("italic").toBool();
    box.underline = value("underline").toBool();
    box.text_align = text("align");
    box.vertical_align = text("valign");
    box.line_height = layout::clamp_overlay_line_height(value("line_height").toDouble());
    box.line_gap = layout::clamp_overlay_line_gap(value("line_gap").toInt());
    box.letter_spacing = layout::clamp_overlay_letter_spacing(value("letter_spacing").toDouble());
    box.text_case = canvas::text_case_from_string(text("text_case"));
    box.show_chords = value("show_chords").toBool();
    box.chords = layout::clamped({.size_pct = value("chord_size_pct").toInt(),
                                  .gap_pct = value("chord_gap_pct").toInt(),
                                  .color = text("chord_color")});
    for (const auto& line : model::parse_markup_lines(markup)) {
        box.lines.push_back(layout::styled_line(line, box.bold, box.italic, box.underline));
    }
    // Room above each line, in design px. Only a linked box has any; its text
    // does not hold it.
    for (const auto& gap : value("gaps_above").toList()) {
        box.gaps_above.push_back(gap.toInt());
    }
    if (const auto effects = value("effects"); !effects.toMap().isEmpty()) {
        box.effects = to_json(effects).get<canvas::Effects>();
    }
    if (const auto paragraph = value("paragraph"); !paragraph.toMap().isEmpty()) {
        box.paragraph = to_json(paragraph).get<canvas::Paragraph>();
    }
    box.layout = layout::lay_out_overlay(box, measurer);

    painter->save();
    painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    painter->scale(scale, scale);
    render::paint_overlay_box(*painter, box, {.faces = &measurer.faces()});
    painter->restore();
}

}  // namespace seventhslide::app
