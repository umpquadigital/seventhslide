#include "freeform_picture_item.hpp"

#include "preview_resources.hpp"
#include "session_facade.hpp"

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/picture_painter.hpp>

#include <QPainter>

#include <algorithm>

namespace seventhslide::app {

FreeformPictureItem::FreeformPictureItem(QQuickItem* parent)
    : SessionBoundPaintedItem(parent)
{
    setAntialiasing(true);
    connect(this, &FreeformPictureItem::pictureChanged, this, [this] { update(); });
}

void FreeformPictureItem::setObject(const QVariant& object)
{
    const auto was = object_.value<canvas::Object>();
    const auto now = object.value<canvas::Object>();
    object_ = object;
    // A move does not paint it again: a large file is slow to scale.
    if (now.picture != was.picture || now.effects != was.effects) {
        emit pictureChanged();
    }
}

void FreeformPictureItem::paint(QPainter* painter)
{
    SessionFacade* facade = session();
    const double pad = std::max(0.0, padding_);
    const double box_w = width() - 2 * pad;
    const double box_h = height() - 2 * pad;
    if (facade == nullptr || filename_.isEmpty() || box_w <= 0 || box_h <= 0) {
        return;
    }
    const auto url = model::media_ref_url(model::k_images_subdir, filename_.toStdString());
    if (!url) {
        return;
    }
    const QImage full = facade->previews().image_cache()->get(*url);
    if (full.isNull()) {
        return;
    }
    const qreal dpr = painter->device()->devicePixelRatioF();
    const QImage picture = render::shrunk_to_show(full, box_w * dpr, box_h * dpr);
    const auto object = object_.value<canvas::Object>();
    const double scale = scale_factor_ > 0 ? scale_factor_ : 1.0;
    const std::string fit = fit_.toStdString();
    // The effects' sizes are design px: the painter is scaled so they come
    // out as the stage shows the box.
    painter->save();
    painter->translate(pad, pad);
    painter->scale(scale, scale);
    const QRectF box(0, 0, box_w / scale, box_h / scale);
    render::paint_with_effects(*painter, object.effects, box, [&](QPainter& p) {
        render::paint_picture(p, picture, box, fit, object.picture.crop, object.picture);
    });
    painter->restore();
}

}  // namespace seventhslide::app
