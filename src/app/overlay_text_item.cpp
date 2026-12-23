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
    if (facade == nullptr || markup_.isEmpty() || width() <= 0 || height() <= 0) {
        return;
    }
    auto& measurer = facade->previews().measurer();

    const double pad = std::max(0.0, padding_);
    layout::OverlayBox box;
    box.x = pad / scale;
    box.y = pad / scale;
    box.w = (width() - 2 * pad) / scale;
    box.h = (height() - 2 * pad) / scale;
    box.font_family = font_family_.isEmpty() ? std::string(canvas::k_default_font_family)
                                             : font_family_.toStdString();
    box.font_size = std::max(1, font_size_);
    box.font_color = font_color_.toStdString();
    box.bold = bold_;
    box.italic = italic_;
    box.underline = underline_;
    box.text_align = text_align_.toStdString();
    box.vertical_align = vertical_align_.toStdString();
    box.line_height = layout::clamp_overlay_line_height(line_height_);
    box.line_gap = layout::clamp_overlay_line_gap(line_gap_);
    box.letter_spacing = layout::clamp_overlay_letter_spacing(letter_spacing_);
    box.text_case = canvas::text_case_from_string(text_case_.toStdString());
    box.show_chords = show_chords_;
    box.chords = layout::clamped({.size_pct = chord_size_pct_,
                                  .gap_pct = chord_gap_pct_,
                                  .color = chord_color_.toStdString()});
    for (const auto& line : model::parse_markup_lines(markup_.toStdString())) {
        box.lines.push_back(layout::styled_line(line, bold_, italic_, underline_));
    }
    for (const auto& gap : gaps_above_) {
        box.gaps_above.push_back(gap.toInt());
    }
    if (!effects_.isEmpty()) {
        box.effects = to_json(QVariant(effects_)).get<canvas::Effects>();
    }
    if (!paragraph_.isEmpty()) {
        box.paragraph = to_json(QVariant(paragraph_)).get<canvas::Paragraph>();
    }
    box.layout = layout::lay_out_overlay(box, measurer);

    painter->save();
    painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    painter->scale(scale, scale);
    render::paint_overlay_box(*painter, box, {.faces = &measurer.faces()});
    painter->restore();
}

}  // namespace seventhslide::app
