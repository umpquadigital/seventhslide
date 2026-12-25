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
    geom::ShapeAdjust adjust;
    adjust.corner = corner_;
    adjust.points = points_;
    adjust.inner = inner_;
    adjust.head = head_;
    adjust.thickness = thickness_;
    for (const auto& entry : path_) {
        if (const auto point = canvas::path_point_from_json(to_json(entry))) {
            adjust.path.push_back(*point);
        }
    }
    adjust.closed = closed_;

    canvas::Fill fill;
    fill.kind = canvas::from_string<canvas::FillKind>(fill_kind_.toStdString());
    fill.color = fill_.toStdString();
    fill.picture.file = fill_picture_file_.toStdString();
    fill.picture.fit = fill_picture_fit_.toStdString();
    fill.gradient.kind = canvas::from_string<canvas::GradientKind>(gradient_kind_.toStdString());
    fill.gradient.angle = gradient_angle_;
    fill.gradient.center_x = gradient_center_x_;
    fill.gradient.center_y = gradient_center_y_;
    if (!gradient_from_.isEmpty() && !gradient_to_.isEmpty()) {
        fill.gradient.stops = {{0.0, gradient_from_.toStdString()}, {1.0, gradient_to_.toStdString()}};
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
    line.color = stroke_.toStdString();
    line.width = stroke_width_;
    line.dash = canvas::from_string<canvas::LineDash>(dash_.toStdString());
    line.start = canvas::from_string<canvas::LineEnd>(line_start_.toStdString());
    line.end = canvas::from_string<canvas::LineEnd>(line_end_.toStdString());

    const auto kind = geom::shape_kind_from_string(kind_.toStdString());
    const qreal scale = scale_factor_ > 0 ? scale_factor_ : 1.0;
    // The effects' sizes are design px: the painter is scaled so they come
    // out as the stage shows the box, and the outline is built at stage size
    // underneath that scale so its geometry is unchanged.
    canvas::Effects effects;
    if (!effects_.isEmpty()) {
        effects = to_json(QVariant(effects_)).get<canvas::Effects>();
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
