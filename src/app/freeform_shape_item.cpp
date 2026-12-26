#include "freeform_shape_item.hpp"

#include "media_controller.hpp"
#include "preview_resources.hpp"
#include "qvariant_json.hpp"
#include "session_facade.hpp"

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/picture_painter.hpp>
#include <seventhslide/render/shape_painter.hpp>

#include <QImage>
#include <QPainter>

#include <string>

namespace seventhslide::app {

FreeformShapeItem::FreeformShapeItem(QQuickItem* parent)
    : SessionBoundPaintedItem(parent)
{
    setAntialiasing(true);
    // Shapes are decoration; clicks belong to the canvas' hit-testing layer.
    setAcceptedMouseButtons(Qt::NoButton);
    connect(this, &FreeformShapeItem::shapeChanged, this, [this] { update(); });
}

void FreeformShapeItem::connect_session(SessionFacade& session)
{
    keep(connect(session.media(), &MediaController::filesArrived, this, [this] { update(); }));
}

void FreeformShapeItem::paint(QPainter* painter)
{
    const qreal pad = padding_ > 0 ? padding_ : 0.0;
    const qreal box_w = width() - pad * 2.0;
    const qreal box_h = height() - pad * 2.0;
    if (!painter || box_w <= 0 || box_h <= 0) {
        return;
    }
    const auto value = [this](const char* key) { return object_.value(QLatin1StringView(key)); };
    const auto text = [&value](const char* key) { return value(key).toString().toStdString(); };
    const auto number = [&value](const char* key) { return value(key).toDouble(); };

    geom::ShapeAdjust adjust;
    adjust.corner = number("shape_corner");
    adjust.points = value("shape_points").toInt();
    adjust.inner = number("shape_inner");
    adjust.head = number("shape_head");
    adjust.thickness = number("shape_thickness");
    for (const auto& entry : value("shape_path").toList()) {
        if (const auto point = canvas::path_point_from_json(to_json(entry))) {
            adjust.path.push_back(*point);
        }
    }
    adjust.closed = value("shape_closed").toBool();

    canvas::Fill fill;
    fill.kind = canvas::from_string<canvas::FillKind>(text("fill_kind"));
    fill.color = text("fill");
    fill.picture.file = text("fill_picture_file");
    fill.picture.fit = text("fill_picture_fit");
    fill.gradient.kind = canvas::from_string<canvas::GradientKind>(text("gradient_kind"));
    fill.gradient.angle = number("gradient_angle");
    fill.gradient.center_x = number("gradient_center_x");
    fill.gradient.center_y = number("gradient_center_y");
    const std::string from = text("gradient_from");
    const std::string to = text("gradient_to");
    if (!from.empty() && !to.empty()) {
        fill.gradient.stops = {{0.0, from}, {1.0, to}};
    }
    // A picture fill's file, through the session's cache; null paints nothing.
    QImage picture;
    if (SessionFacade* facade = session(); facade != nullptr && fill.kind == canvas::FillKind::Picture) {
        if (const auto url = canvas::fill_picture_url(fill); url) {
            const qreal dpr = painter->device() != nullptr ? painter->device()->devicePixelRatioF() : 1.0;
            picture = render::shrunk_to_show(facade->previews().image_cache()->get(*url), box_w * dpr,
                                             box_h * dpr);
        }
    }
    canvas::Line line;
    line.color = text("stroke");
    line.width = number("stroke_width");
    line.dash = canvas::from_string<canvas::LineDash>(text("line_dash"));
    line.start = canvas::from_string<canvas::LineEnd>(text("line_start"));
    line.end = canvas::from_string<canvas::LineEnd>(text("line_end"));

    const auto kind = text("type") == "shape" ? geom::shape_kind_from_string(text("shape_kind"))
                                              : geom::ShapeKind::Rectangle;
    const qreal scale = scale_factor_ > 0 ? scale_factor_ : 1.0;
    // The effects' sizes are design px: the painter is scaled so they come
    // out as the stage shows the box, and the outline is built at stage size
    // underneath that scale so its geometry is unchanged.
    canvas::Effects effects;
    if (const auto stored = value("effects"); !stored.toMap().isEmpty()) {
        effects = to_json(stored).get<canvas::Effects>();
    }
    painter->save();
    painter->translate(pad, pad);
    painter->scale(scale, scale);
    // A mitred stroke reaches twice its width past the outline, as on the output.
    const double reach = render::line_reach(line);
    const QRectF body(-reach, -reach, box_w / scale + 2 * reach, box_h / scale + 2 * reach);
    render::paint_with_effects(*painter, effects, body, [&](QPainter& p) {
        p.save();
        p.scale(1.0 / scale, 1.0 / scale);
        render::paint_shape_outline(p, kind, box_w, box_h, adjust, fill, line, scale, &picture);
        p.restore();
    });
    painter->restore();
}

} // namespace seventhslide::app
