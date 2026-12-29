#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/shape_painter.hpp>

#include <seventhslide/render/css_color.hpp>
#include <seventhslide/freeform/paint.hpp>
#include <seventhslide/render/element_raster_cache.hpp>
#include <seventhslide/render/image_painter.hpp>
#include <seventhslide/render/object_fit.hpp>
#include <seventhslide/media/media_player.hpp>
#include <seventhslide/layout/box_font.hpp>
#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/qt_font_faces.hpp>
#include <seventhslide/layout/scroll.hpp>
#include <seventhslide/layout/word_wrap.hpp>
#include <seventhslide/scene/text_metrics.hpp>
#include <seventhslide/scene/chrome_text.hpp>

#include <QDateTime>
#include <QFont>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QImage>
#include <QBrush>
#include <QPaintDevice>
#include <QHash>
#include <QPainterPath>
#include <QRawFont>
#include <QString>
#include <QTextLayout>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::render {
namespace {

/// The top of a block ``height`` tall in ``area``: at its top or its bottom as
/// ``valign`` says, else in the middle.
[[nodiscard]] double block_top(const QRectF& area, std::string_view valign, double height)
{
    if (valign == "bottom") {
        return area.bottom() - height;
    }
    return valign == "top" ? area.top() : area.top() + (area.height() - height) * 0.5;
}

/// ``style`` as a paint font: the shared face cache when there is one, else a
/// plain QFont with the same request.
[[nodiscard]] layout::ResolvedQtFont resolve_span_font(const layout::QtFontFaces* faces,
                                                       const layout::FontStyle& style)
{
    if (faces) {
        return faces->resolve(style);
    }
    layout::ResolvedQtFont out;
    out.font = QFont(QString::fromStdString(style.family));
    out.font.setPixelSize(std::max(1, static_cast<int>(std::lround(style.size_px))));
    out.font.setStyleStrategy(QFont::PreferAntialias);
    out.font.setWeight(style.bold ? QFont::Bold : QFont::Normal);
    out.font.setItalic(style.italic);
    const double tracking = layout::clamp_letter_spacing_px(style.letter_spacing);
    if (tracking != 0.0) {
        out.font.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
    }
    layout::apply_text_case(out.font, style.text_case);
    return out;
}

[[nodiscard]] double painter_design_scale(const QPainter& painter)
{
    const QTransform t = painter.worldTransform();
    return std::hypot(t.m11(), t.m12()) / painter.device()->devicePixelRatioF();
}

/// Whether the font engine's glyph raster carries the outline's weight at
/// output scale: FreeType's does, Core Text's does not (see draw_text).
#if defined(Q_OS_DARWIN)
constexpr bool k_raster_is_faithful = false;
#else
constexpr bool k_raster_is_faithful = true;
#endif

struct GlyphOutline {
    QPainterPath path;
    /// False when ``path`` is empty, or (where the raster is not faithful)
    /// some glyph has no outline to fill - a colour-bitmap emoji in the run.
    /// Filling ``path`` would leave that glyph out.
    bool complete = true;
};

/// True when some glyph of ``text`` has ink but no outline (a colour bitmap).
[[nodiscard]] bool has_outline_less_glyph(const QFont& font, const QString& text)
{
    QTextLayout layout(text, font);
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();
    for (const QGlyphRun& run : layout.glyphRuns()) {
        const QRawFont raw = run.rawFont();
        for (const quint32 glyph : run.glyphIndexes()) {
            if (raw.pathForGlyph(glyph).isEmpty() && !raw.boundingRect(glyph).isEmpty()) {
                return true;
            }
        }
    }
    return false;
}

/**
 * Glyph outlines for one run, baseline at the origin, in design pixels.
 *
 * Shaping a slide's runs into paths roughly doubles its paint at preview
 * scale, so keep the recent runs for redraws (stepping back a slide,
 * thumbnails). Paths are pure geometry - one entry serves every scale the
 * run is drawn at. The cache simply empties past 512 runs: walking a
 * 420-slide service, stepping back costs the same as a warm repaint, so an
 * LRU would buy nothing ("bench: preview text across a service").
 */
[[nodiscard]] const GlyphOutline& glyph_outline(const QFont& font, const QString& text)
{
    static thread_local QHash<QString, GlyphOutline> cache;
    const QString key = font.key() + QLatin1Char('\x1f') + text;
    if (auto it = cache.constFind(key); it != cache.constEnd()) {
        return *it;
    }
    if (cache.size() > 512) {
        cache.clear();
    }
    GlyphOutline glyphs;
    glyphs.path.addText(QPointF(0, 0), font, text);
    glyphs.complete =
        !glyphs.path.isEmpty() && (k_raster_is_faithful || !has_outline_less_glyph(font, text));
    return *cache.insert(key, std::move(glyphs));
}

void apply_synthetic_embolden(QPainter& painter,
                              const QPointF& pos,
                              const QPainterPath& glyphs,
                              double width_px)
{
    if (glyphs.isEmpty()) {
        return;
    }
    QPainterPathStroker stroker;
    stroker.setWidth(width_px);
    stroker.setJoinStyle(Qt::RoundJoin);
    stroker.setCapStyle(Qt::RoundCap);
    painter.save();
    painter.translate(pos);
    painter.fillPath(stroker.createStroke(glyphs), QBrush(painter.pen().color()));
    painter.restore();
}

/// Underline as geometry. `addText` returns glyph outlines only, so the
/// decoration Qt would have drawn with the text has to be drawn beside it.
void draw_underline(QPainter& painter,
                    const QPointF& pos,
                    const QString& text,
                    const QFont& font)
{
    const QFontMetricsF fm(font);
    const double width = fm.horizontalAdvance(text);
    if (width <= 0.0) {
        return;
    }
    const double thickness = std::max(1.0, fm.lineWidth());
    painter.fillRect(QRectF(pos.x(), pos.y() + fm.underlinePos(), width, thickness),
                     QBrush(painter.pen().color()));
}

/// The outline round each glyph, under the glyph: the stroke centered on its
/// edge, as PowerPoint draws a text outline. Its width is above 0.
void draw_text_outline(QPainter& painter,
                       const QPointF& pos,
                       const QString& text,
                       const layout::ResolvedQtFont& face,
                       const canvas::TextOutline& outline)
{
    const QColor color = css_color(outline.color);
    if (!color.isValid() || color.alpha() == 0) {
        return;
    }
    const QPainterPath& glyphs = glyph_outline(face.font, text).path;
    if (glyphs.isEmpty()) {
        return;
    }
    QPen pen(color);
    pen.setWidthF(outline.width);
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCapStyle(Qt::RoundCap);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.translate(pos);
    painter.strokePath(glyphs, pen);
    painter.restore();
}

void draw_text(QPainter& painter,
               const QPointF& pos,
               const QString& text,
               const layout::ResolvedQtFont& face,
               const canvas::TextOutline& outline)
{
    if (outline.width > 0.0) {
        draw_text_outline(painter, pos, text, face, outline);
    }
    const double scale = painter_design_scale(painter);
    // Previews paint the 1920px stage at ~0.15-0.25, so a 20px copyright line
    // lands on 3 device pixels. A glyph raster that small is grid-fit and
    // darkened (CFF faces come out over twice the ink), whatever the pixel
    // size, hinting preference or style strategy. So the design-size outlines
    // are filled instead: they scale linearly, and weight and advances match
    // the output. On FreeType, output windows draw at scale >= 0.5, where the
    // raster is faithful and much cheaper, so they keep it.
    //
    // Core Text is never faithful: Qt rasterizes glyphs up to 64 device px
    // (larger ones it fills itself) with font smoothing on, which dilates every
    // stem (~30% more ink at 18px). No font setting turns that off, so on macOS
    // every scale is filled from outlines.
    const QPainterPath* glyphs = nullptr;
    if (scale > 0.0 && (scale < 0.5 || !k_raster_is_faithful)) {
        // A colour-bitmap glyph (emoji) has no outline to fill, so a run with
        // one falls through to the raster: a touch heavy, but filling the rest
        // would leave a hole the output screen does not have.
        const GlyphOutline& filled = glyph_outline(face.font, text);
        if (filled.complete) {
            glyphs = &filled.path;
        }
    }
    if (glyphs != nullptr) {
        // On macOS, at output scale too: the origin on the 1/64 px grid, as Qt
        // places the glyphs it fills itself, so the edge pixels round alike
        // wherever the run is drawn and an element's cached raster stays
        // identical to drawing it live.
        const QPointF origin = k_raster_is_faithful
            ? pos
            : QPointF(std::round(pos.x() * 64.0) / 64.0, std::round(pos.y() * 64.0) / 64.0);
        painter.save();
        painter.translate(origin);
        painter.fillPath(*glyphs, QBrush(painter.pen().color()));
        painter.restore();
        if (face.needs_synthetic_embolden()) {
            apply_synthetic_embolden(painter, origin, *glyphs, face.synthetic_embolden_px);
        }
        if (face.font.underline()) {
            draw_underline(painter, pos, text, face.font);
        }
        return;
    }

    painter.setFont(face.font);
    painter.drawText(pos, text);
    if (face.needs_synthetic_embolden()) {
        apply_synthetic_embolden(painter, pos, glyph_outline(face.font, text).path,
                                 face.synthetic_embolden_px);
    }
}

[[nodiscard]] double span_advance(const layout::ResolvedQtFont& face, const QString& text)
{
    return QFontMetricsF(face.font).horizontalAdvance(text) + face.synthetic_embolden_px;
}

/// Measures exactly as paint draws: the face ``faces`` resolves, or a plain
/// QFont when there is no face cache. For what reaches paint unmeasured: a
/// clock, whose words only exist now, and frames assembled by hand.
class PaintTextMeasurer final : public layout::ITextMeasurer {
public:
    explicit PaintTextMeasurer(const layout::QtFontFaces* faces)
        : faces_(faces)
    {
    }

    [[nodiscard]] double measure_width(std::string_view text,
                                       const layout::FontStyle& style) override
    {
        if (text.empty()) {
            return 0.0;
        }
        return span_advance(resolve_span_font(faces_, style),
                            QString::fromUtf8(text));
    }

    [[nodiscard]] layout::FontMetrics font_metrics(const layout::FontStyle& style) override
    {
        return layout::vertical_metrics(resolve_span_font(faces_, style).font);
    }

private:
    const layout::QtFontFaces* faces_;
};

/// ``text`` at ``pos``, set in ``box`` with ``style`` over it: in the style's
/// own color or else ``color``, underlined by the style or by ``underline``.
void draw_span(QPainter& painter,
               const QPointF& pos,
               const std::string& text,
               const model::TextStyle& style,
               const layout::QtFontFaces* faces,
               const layout::FontStyle& box,
               const QColor& color,
               const canvas::TextOutline& outline,
               bool underline = false)
{
    auto face = resolve_span_font(faces, layout::span_font_style(box, style));
    face.font.setUnderline(underline || style.underline);
    painter.setPen(css_color_or(style.color, color));
    draw_text(painter, pos, QString::fromStdString(text), face, outline);
}

/// ``runs`` at the offsets ``x`` holds for them, from ``left``.
void draw_runs(QPainter& painter,
               const model::RichLine& runs,
               const std::vector<double>& x,
               double left,
               double baseline_y,
               const layout::QtFontFaces* faces,
               const layout::FontStyle& box,
               const QColor& color,
               const canvas::TextOutline& outline,
               bool underline)
{
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const auto& span = runs[i];
        const double rise = box.size_px * (std::max(0, span.style.baseline_rise_pct) / 100.0);
        draw_span(painter, QPointF(left + x[i], baseline_y - rise), span.text, span.style, faces,
                  box, color, outline, underline);
    }
}

void draw_chord_line(QPainter& painter,
                     const layout::ChordLine& chords,
                     const layout::ChordStyle& style,
                     const scene::SceneLineMetrics& metrics,
                     double left,
                     double top_y,
                     const layout::QtFontFaces* faces,
                     const layout::FontStyle& lyric_box,
                     const QColor& lyric_color,
                     const canvas::TextOutline& outline,
                     bool underline)
{
    const auto chord_face = resolve_span_font(faces, layout::chord_font(lyric_box, style));
    const QColor chord_color =
        css_color_or(style.color, css_color_or(layout::k_default_chord_color, lyric_color));
    const double chord_baseline = top_y + metrics.chord_baseline;
    const double lyric_baseline = top_y + metrics.baseline;

    for (std::size_t i = 0; i < chords.items.size(); ++i) {
        const auto& it = chords.items[i];
        if (it.kind == layout::ChordItemKind::Space) {
            continue;
        }
        const double cx = left + metrics.x[i];
        if (it.cell.chord.has_value() && !it.cell.chord->empty()) {
            painter.setPen(chord_color);
            draw_text(painter, QPointF(cx, chord_baseline),
                      QString::fromStdString(*it.cell.chord), chord_face, outline);
        }
        if (!it.cell.syllable.empty()) {
            // At the box's size: chord rows have a fixed height, so
            // ``<size>`` does not apply there.
            model::TextStyle cell_style = it.cell.style;
            cell_style.size_pct = 100;
            draw_span(painter, QPointF(cx, lyric_baseline), it.cell.syllable, cell_style, faces,
                      lyric_box, lyric_color, outline, underline);
        }
    }
    if (!metrics.hyphens.empty()) {
        const auto hyphen_face = resolve_span_font(faces, lyric_box);
        painter.setPen(lyric_color);
        for (const double hx : metrics.hyphens) {
            draw_text(painter, QPointF(left + hx, lyric_baseline), QStringLiteral("-"), hyphen_face,
                      outline);
        }
    }
}

/// Whether ``metrics`` still describes ``line``: one offset per run or chord item.
[[nodiscard]] bool metrics_fit(const scene::SceneTextLine& line,
                               const scene::SceneLineMetrics& metrics) noexcept
{
    return metrics.x.size()
        == (line.chords.items.empty() ? line.runs.size() : line.chords.items.size());
}

/// How far an overlay box's words paint past the box: their shadow.
[[nodiscard]] double overlay_reach(const layout::OverlayBox& box)
{
    canvas::Effects shadow_only;
    shadow_only.text_shadow = box.effects.text_shadow;
    return canvas::effects_reach(shadow_only);
}

[[nodiscard]] QRectF frame_of(const canvas::TextBox& box)
{
    const canvas::BoxRect frame = box.frame();
    return {frame.x, frame.y, frame.w, frame.h};
}

/// Everything a body box paints: its frame, its line, its effects and its
/// words' shadow. Its raster covers this, and the direct draw is clipped to it.
[[nodiscard]] QRectF body_bounds(const canvas::TextBox& box)
{
    const double reach = line_reach(box.line) + 1.0 + canvas::effects_reach(box.effects);
    return frame_of(box).adjusted(-reach, -reach, reach, reach);
}

/// The text box drawn directly. Callers have checked it has lines and area.
void paint_text_content_live(QPainter& painter,
                             const scene::SceneTextContent& text,
                             const layout::QtFontFaces* faces,
                             const QImage* picture)
{
    const auto& box = text.box;
    const QRectF inner(box.x, box.y, box.width, box.height);

    PaintTextMeasurer measurer(faces);
    std::vector<scene::SceneLineMetrics> measured;
    std::vector<const scene::SceneLineMetrics*> metrics;
    measured.reserve(text.lines.size());
    metrics.reserve(text.lines.size());
    double content_h = 0;
    for (const auto& line : text.lines) {
        if (line.metrics && metrics_fit(line, *line.metrics)) {
            metrics.push_back(&*line.metrics);
        } else {
            measured.push_back(scene::measure_text_line(line, box, text.chords, measurer));
            metrics.push_back(&measured.back());
        }
        content_h += line.margin_top_px + metrics.back()->height;
    }

    painter.save();
    painter.setOpacity(painter.opacity() * box.opacity);
    // Clipped to everything the box paints, the frame behind the words, with
    // its effects; then the words, clipped to their rectangle, over their
    // shadow.
    painter.setClipRect(body_bounds(box), Qt::IntersectClip);
    paint_rect_frame(painter, frame_of(box), box.fill, box.line, box.effects, picture);

    const QColor box_color = css_color_or(box.color, QColor(Qt::white));
    const canvas::TextOutline& outline = box.effects.text_outline;
    const auto words = [&](QPainter& p) {
        p.save();
        p.setClipRect(inner, Qt::IntersectClip);
        double y = block_top(inner, box.valign, content_h);
        for (std::size_t i = 0; i < text.lines.size(); ++i) {
            const auto& line = text.lines[i];
            const auto& m = *metrics[i];
            y += line.margin_top_px;
            // On the left unless ``align`` says otherwise.
            double x = inner.left();
            if (box.align == "right") {
                x = inner.right() - m.width;
            } else if (box.align == "center") {
                x = inner.left() + (inner.width() - m.width) * 0.5;
            }
            // The line's type over the box's: follow-lines sets its active
            // line and other lines apart.
            const auto type = canvas::painted_type(box, line.type);
            const auto font = layout::make_font_style(box, line.type);
            const QColor color = css_color_or(type.color, box_color);
            if (!line.chords.items.empty()) {
                draw_chord_line(p, line.chords, text.chords, m, x, y, faces, font, color, outline,
                                type.underline);
            } else {
                draw_runs(p, line.runs, m.x, x, y + m.baseline, faces, font, color, outline,
                          type.underline);
            }
            y += m.height;
        }
        p.restore();
    };
    paint_with_effects(painter, {.shadow = box.effects.text_shadow}, inner, words);

    painter.restore();
}

/// What turns ``box`` about its middle.
[[nodiscard]] QTransform overlay_turn(const layout::OverlayBox& box)
{
    return turned_in_place(QRectF(box.x, box.y, box.w, box.h), box.rotation);
}

/// One overlay box drawn directly. Callers have checked it has lines and area.
void paint_overlay_box_live(QPainter& painter,
                            const layout::OverlayBox& box,
                            const layout::QtFontFaces* faces,
                            EffectsCache* kept)
{
    PaintTextMeasurer measurer(faces);
    std::optional<layout::OverlayLayout> measured;
    if (!box.layout) {
        measured = layout::lay_out_overlay(box, measurer);
    }
    const auto& laid_out = box.layout ? *box.layout : *measured;

    // The words sit inside the margins; they are clipped to the box, and
    // their shadow falls past it.
    const auto& margins = box.paragraph.margins;
    const QRectF outer(box.x, box.y, box.w, box.h);
    const QRectF rect =
        outer.adjusted(margins.left, margins.top, -margins.right, -margins.bottom);
    const double reach = overlay_reach(box);
    const QColor color = css_color_or(box.font_color, QColor(Qt::white));
    // Box bold and italic are already on the runs; fitting the box may have
    // scaled the type (the runs carry their own sizes, scaled with it).
    const double size_px = box.font_size * laid_out.font_scale;
    const layout::FontStyle base{.family = box.font_family,
                                 .size_px = size_px > 0.0 ? size_px : 1.0,
                                 .letter_spacing = box.letter_spacing * laid_out.font_scale,
                                 .text_case = box.text_case};

    const double top = block_top(rect, box.vertical_align, laid_out.height);
    const canvas::TextOutline& outline = box.effects.text_outline;
    const auto words = [&](QPainter& p) {
        p.save();
        p.setClipRect(outer, Qt::IntersectClip);
        // Each row aligned in its column (the whole width in one).
        const double column_w = layout::overlay_column_width(box);
        for (const auto& row : laid_out.rows) {
            double left = rect.left() + row.x;
            const std::string_view align = row.align.empty() ? std::string_view(box.text_align) : row.align;
            if (align == "right") {
                left += column_w - row.width;
            } else if (align == "center") {
                left += (column_w - row.width) * 0.5;
            }
            for (const auto& run : row.runs) {
                draw_span(p, QPointF(left + run.x, top + row.y + run.baseline), run.text, run.style,
                          faces, base, color, outline);
            }
            if (!row.chords.empty()) {
                p.setPen(css_color_or(box.chords.color,
                                      css_color_or(layout::k_default_chord_color, color)));
            }
            for (const auto& chord : row.chords) {
                auto chord_style = layout::chord_font(base, box.chords);
                chord_style.size_px = chord.size_px;
                draw_text(p, QPointF(left + chord.x, top + row.y + chord.baseline),
                          QString::fromStdString(chord.text),
                          resolve_span_font(faces, chord_style), outline);
            }
        }
        p.restore();
    };
    painter.save();
    painter.setTransform(overlay_turn(box), true);
    // Narrows the clip: a Wipe's, say, holds for the words too.
    painter.setClipRect(outer.adjusted(-reach, -reach, reach, reach), Qt::IntersectClip);
    paint_with_effects(painter, {.shadow = box.effects.text_shadow}, rect, words, kept);
    painter.restore();
}

/// Make the point ``by`` from ``from``, each moved to the nearest whole device
/// pixel, ``painter``'s origin. What is drawn there then lands on the same part
/// of a pixel wherever ``from`` is, so one raster of it serves
/// (``ElementRasterCache``), and rows ``by`` apart stay as far apart. For a
/// painter that is not turned.
void move_to_whole_pixels(QPainter& painter, const QPointF& from, const QPointF& by)
{
    const QTransform device = painter.deviceTransform();
    const QPointF start = device.map(from);
    const qreal dpr = painter.device()->devicePixelRatioF();
    painter.setWorldTransform(QTransform(device.m11(), 0, 0, device.m22(),
                                         std::round(start.x()) + std::round(by.x() * device.m11()),
                                         std::round(start.y()) + std::round(by.y() * device.m22()))
                              * QTransform::fromScale(1.0 / dpr, 1.0 / dpr));
}

/// A box whose words scroll: each row in the box now is a box of its own, moved
/// to where it is.
void paint_scrolling_box(QPainter& painter, const layout::OverlayBox& box, const PaintContext& ctx)
{
    std::optional<layout::OverlayLayout> measured;
    if (!box.layout) {
        PaintTextMeasurer measurer(ctx.faces);
        measured = layout::lay_out_overlay(box, measurer);
    }
    const auto& laid = box.layout ? *box.layout : *measured;
    std::optional<double> at_ms;
    if (ctx.scrolls != nullptr) {
        if (const auto it = ctx.scrolls->find(box.id); it != ctx.scrolls->end()) {
            at_ms = it->second;
        }
    }

    const bool sideways = box.scroll.sideways();
    const auto& margins = box.paragraph.margins;
    const QRectF outer(box.x, box.y, box.w, box.h);
    const QRectF inner =
        outer.adjusted(margins.left, margins.top, -margins.right, -margins.bottom);
    // Room for what a row paints past its own edges: an outline, a letter that
    // leans or hangs out of its line.
    const double pad = std::ceil(box.font_size * 0.5 + box.effects.text_outline.width);

    layout::OverlayBox one;
    static_cast<canvas::BoxType&>(one) = box;
    one.text_align = "left";
    one.vertical_align = "top";
    one.effects = box.effects;
    one.paragraph.margins = {.left = pad, .top = pad, .right = pad, .bottom = pad};
    one.lines.emplace_back();

    painter.save();
    painter.setTransform(overlay_turn(box), true);
    // The words go out of sight at the ends they pass; on the other two sides
    // their shadow falls past the box as another's does.
    const double reach = overlay_reach(box);
    painter.setClipRect(sideways ? outer.adjusted(0, -reach, 0, reach)
                                 : outer.adjusted(-reach, 0, reach, 0),
                        Qt::IntersectClip);
    PaintContext res = ctx;
    const bool turned = painter.deviceTransform().type() > QTransform::TxScale;
    if (turned) {
        res.rasters = nullptr;  // somewhere new between the pixels on each frame
    }
    const double top = sideways ? block_top(inner, box.vertical_align, laid.height) : 0.0;
    const double hangs = pad + reach;
    for (const double offset : layout::scroll_offsets(box, laid, at_ms)) {
        const QPointF from = sideways ? QPointF(outer.left() + offset, top)
                                      : QPointF(inner.left(), outer.top() + offset);
        for (const auto& row : laid.rows) {
            QPointF by(row.x, row.y);
            if (!sideways) {
                const std::string_view align =
                    row.align.empty() ? std::string_view(box.text_align) : row.align;
                const double room = inner.width() - row.width;
                by.setX(align == "right" ? room : align == "center" ? room * 0.5 : 0.0);
            }
            const QRectF covers = QRectF(from + by, QSizeF(row.width, row.height + row.overhang))
                                      .adjusted(-hangs, -hangs, hangs, hangs);
            if (row.runs.empty() || !covers.intersects(outer)) {
                continue;
            }
            one.w = row.width + 2 * pad;
            one.h = row.height + row.overhang + 2 * pad;
            auto& alone = one.layout.emplace();
            alone.rows.push_back(row);
            alone.rows.front().x = 0;
            alone.rows.front().y = 0;
            alone.rows.front().align.clear();
            alone.height = row.height;
            painter.save();
            by -= QPointF(pad, pad);
            if (turned) {
                painter.translate(from + by);
            } else {
                move_to_whole_pixels(painter, from, by);
            }
            paint_overlay_box(painter, one, res);
            painter.restore();
        }
    }
    painter.restore();
}

}  // namespace

void paint_text_content(QPainter& painter,
                        const scene::SceneTextContent& text,
                        const PaintContext& ctx)
{
    if (text.lines.empty() || text.box.width <= 0 || text.box.height <= 0) {
        return;
    }
    const QImage picture = fill_picture(text.box.fill, ctx);
    ElementRasterCache::draw(
        painter, ctx.rasters, text, ElementInputs{ctx.faces, picture.cacheKey()},
        {.bounds = body_bounds(text.box)},
        [&](QPainter& p) { paint_text_content_live(p, text, ctx.faces, &picture); });
}

void paint_overlay_box(QPainter& painter, const layout::OverlayBox& box, const PaintContext& ctx)
{
    if (box.lines.empty() || box.w <= 0 || box.h <= 0) {
        return;
    }
    if (box.scroll.on) {
        paint_scrolling_box(painter, box, ctx);
        return;
    }
    const double reach = overlay_reach(box);
    const QRectF bounds =
        overlay_turn(box).mapRect(QRectF(box.x, box.y, box.w, box.h).adjusted(-reach, -reach, reach, reach));
    EffectsCache* const kept = ctx.fading_effects(painter);
    ElementRasterCache::draw(
        painter, ctx.rasters, box, ElementInputs{ctx.faces}, {.bounds = bounds},
        [&](QPainter& p) { paint_overlay_box_live(p, box, ctx.faces, kept); });
}

std::optional<ClockFace> clock_face(const canvas::Object& clock, const PaintContext& ctx)
{
    const QDateTime when = ctx.now.isValid() ? ctx.now : QDateTime::currentDateTime();
    switch (clock.clock_mode) {
    case scene::ClockMode::Countdown:
        return ClockFace{.text = ctx.video_clock == nullptr
                                     ? "-0:12"
                                     : media::format_video_countdown(ctx.video_clock->position_sec,
                                                                     ctx.video_clock->duration_sec)};
    case scene::ClockMode::Timer: {
        if (ctx.clock_timers == nullptr) {
            return ClockFace{.text = std::string(scene::k_sample_timer_text)};
        }
        auto reading = ctx.clock_timers->read_clock(clock.clock_timer, when.toMSecsSinceEpoch());
        if (!reading) {
            return std::nullopt;
        }
        ClockFace face{.text = std::move(reading->text)};
        if (reading->over) {
            face.color = clock.clock_timer.over_color;
        }
        return face;
    }
    case scene::ClockMode::WallClock:
        break;
    }
    return ClockFace{.text = scene::format_wall_clock_hms(when.time().hour(), when.time().minute(),
                                                          when.time().second(), clock.clock_24h,
                                                          clock.clock_seconds)};
}

void paint_clock_object(QPainter& painter, const canvas::Object& clock,
                        const ClockFace& face, const PaintContext& ctx)
{
    if (face.text.empty()) {
        return;
    }
    // A clock is a text box whose words arrive at paint time, so it lays out
    // through the same painter: dragging its handles moves and aligns the time
    // exactly as it would any other box.
    layout::OverlayBox box;
    static_cast<canvas::BoxRect&>(box) = clock;
    static_cast<canvas::BoxType&>(box) = clock;
    if (!face.color.empty()) {
        box.font_color = face.color;
    }
    box.rotation = clock.rotation;
    canvas::fill_type_defaults(box, freeform::type_defaults(freeform::ObjectType::Clock));
    box.line_height = canvas::k_default_line_height;
    box.effects = clock.effects;
    box.lines.push_back(layout::styled_line(model::RichLine{model::TextSpan{face.text, {}}},
                                            clock.bold, clock.italic, clock.underline));

    painter.save();
    painter.setOpacity(painter.opacity() * clock.opacity);
    // The clock's text is part of the box, so each second is its own raster.
    paint_overlay_box(painter, box, ctx);
    painter.restore();
}

std::optional<int> next_clock_change_ms(const scene::SceneFrame& frame, const QDateTime& now)
{
    std::optional<std::int64_t> soonest;
    const auto sooner = [&](std::int64_t ms) { soonest = std::min(soonest.value_or(ms), ms); };
    for (const auto& obj : frame.objects) {
        if (!obj.object || obj.object->type != canvas::ObjectType::Clock) {
            continue;
        }
        // One standing still is looked at each second all the same: a timer
        // comes back by itself (a time of day's, the next day), and the
        // computer's clock can be set.
        std::int64_t in = 1000;
        if (obj.object->clock_mode == scene::ClockMode::WallClock) {
            in = 1000 - now.time().msec();
        } else if (obj.object->clock_mode == scene::ClockMode::Timer && frame.clock_timers) {
            const auto reading =
                frame.clock_timers->read_clock(obj.object->clock_timer, now.toMSecsSinceEpoch());
            if (reading && reading->changes_in_ms > 0) {
                in = reading->changes_in_ms;
            }
        }
        sooner(in);
    }
    for (const auto& layer : frame.stacked_below) {
        if (const auto in = next_clock_change_ms(*layer, now)) {
            sooner(*in);
        }
    }
    return soonest ? std::optional(static_cast<int>(std::clamp<std::int64_t>(*soonest, 1, 1000))) : std::nullopt;
}

bool scene_frame_has_clock(const scene::SceneFrame& frame)
{
    const bool own = std::any_of(frame.objects.begin(), frame.objects.end(),
                                 [](const scene::SceneObject& obj) {
                                     return obj.object
                                         && obj.object->type == canvas::ObjectType::Clock;
                                 });
    return own
        || std::any_of(frame.stacked_below.begin(), frame.stacked_below.end(),
                       [](const scene::SharedSceneFrame& layer) {
                           return scene_frame_has_clock(*layer);
                       });
}

}  // namespace seventhslide::render
