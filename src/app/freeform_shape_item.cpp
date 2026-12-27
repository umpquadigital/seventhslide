#include "freeform_shape_item.hpp"

#include "preview_resources.hpp"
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
    connect(this, &FreeformShapeItem::shapeChanged, this, [this] { update(); });
}

void FreeformShapeItem::paint(QPainter* painter)
{
    const qreal pad = padding_ > 0 ? padding_ : 0.0;
    const qreal box_w = width() - pad * 2.0;
    const qreal box_h = height() - pad * 2.0;
    if (box_w <= 0 || box_h <= 0) {
        return;
    }
    const auto obj = object_.value<canvas::Object>();
    // A picture fill's file, through the session's cache; null paints nothing.
    QImage picture;
    SessionFacade* facade = session();
    if (const auto url = canvas::fill_picture_url(obj.fill); url && facade != nullptr) {
        const qreal dpr = painter->device()->devicePixelRatioF();
        picture = render::shrunk_to_show(facade->previews().image_cache()->get(*url), box_w * dpr, box_h * dpr);
    }
    const auto kind = obj.type == canvas::ObjectType::Shape ? obj.shape_kind : geom::ShapeKind::Rectangle;
    const qreal scale = scale_factor_ > 0 ? scale_factor_ : 1.0;
    // The effects' sizes are design px: the painter is scaled so they come
    // out as the stage shows the box, and the outline is built at stage size
    // underneath that scale so its geometry is unchanged.
    painter->save();
    painter->translate(pad, pad);
    painter->scale(scale, scale);
    // A mitred stroke reaches twice its width past the outline, as on the output.
    const double reach = render::line_reach(obj.line);
    const QRectF body(-reach, -reach, box_w / scale + 2 * reach, box_h / scale + 2 * reach);
    render::paint_with_effects(*painter, obj.effects, body, [&](QPainter& p) {
        p.save();
        p.scale(1.0 / scale, 1.0 / scale);
        render::paint_shape_outline(p, kind, box_w, box_h, obj.shape_adjust, obj.fill, obj.line, scale, &picture);
        p.restore();
    });
    painter->restore();
}

} // namespace seventhslide::app
