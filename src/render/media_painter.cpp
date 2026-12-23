#include <seventhslide/render/media_painter.hpp>

#include <seventhslide/render/object_fit.hpp>

#include <QColor>

namespace seventhslide::render {

QRectF media_area_rect(const scene::SceneFrame& frame)
{
    const auto placed = [&frame](const auto& media) {
        const auto area = (media ? media->area : scene::SceneMediaArea{})
                              .on_canvas(frame.canvas_width, frame.canvas_height);
        return QRectF(area.x, area.y, area.width, area.height);
    };
    switch (frame.mode) {
    case scene::SceneMode::Image:
        return placed(frame.image);
    case scene::SceneMode::Video:
        return placed(frame.video);
    case scene::SceneMode::Web:
        return placed(frame.web);
    case scene::SceneMode::Live:
        return placed(frame.live);
    case scene::SceneMode::Empty:
    case scene::SceneMode::Song:
    case scene::SceneMode::Bible:
    case scene::SceneMode::Freeform:
    case scene::SceneMode::Audio:
        break;
    }
    return {};
}

void paint_plate(QPainter& painter,
                 const QRectF& area,
                 const QImage* picture,
                 std::string_view fit,
                 VideoLayer* layer)
{
    painter.save();
    painter.setClipRect(area, Qt::IntersectClip);
    painter.fillRect(area, QColor(Qt::black));
    if (picture != nullptr) {
        const ObjectFitPlacement place =
            object_fit(fit, picture->width(), picture->height(), area.x(), area.y(), area.width(),
                       area.height());
        if (!place.empty()) {
            paint_video_picture(painter,
                                QRectF(place.dst_x, place.dst_y, place.dst_w, place.dst_h),
                                *picture,
                                QRectF(place.src_x, place.src_y, place.src_w, place.src_h), layer);
        }
    }
    painter.restore();
}

void paint_source_media(QPainter& painter, const scene::SceneFrame& frame, const PaintContext& ctx)
{
    if (frame.is_blank) {
        return;
    }
    const auto paint = [&](const auto& media, std::string_view fit, VideoLayer* layer = nullptr) {
        const QRectF area = media_area_rect(frame);
        if (media.area.enabled && area.isValid()) {
            paint_plate(painter, area, source_image(ctx.source_frames, media.source), fit, layer);
        }
    };
    if (frame.mode == scene::SceneMode::Video && frame.video && !frame.video->url.empty()) {
        paint(*frame.video, "contain", ctx.video_layer);
    } else if (frame.mode == scene::SceneMode::Web && frame.web) {
        paint(*frame.web, frame.web->fit);
    } else if (frame.mode == scene::SceneMode::Live && frame.live
               && !live_shown_clear(frame, ctx.source_frames)) {
        paint(*frame.live, "contain");
    }
}

void paint_video_picture(QPainter& painter,
                         const QRectF& dest,
                         const QImage& picture,
                         const QRectF& source,
                         VideoLayer* layer)
{
    if (layer == nullptr || layer->picture != &picture) {
        painter.drawImage(dest, picture, source);
        return;
    }
    layer->target = painter.deviceTransform().mapRect(dest);
    layer->source = source;
    painter.save();
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.fillRect(dest, Qt::black);
    painter.restore();
}

std::string_view live_let_go_when_lost(const scene::SceneFrame& frame)
{
    if (frame.mode != scene::SceneMode::Live || !frame.live || !frame.live->clear_when_lost) {
        return {};
    }
    return frame.live->source;
}

bool live_shown_clear(const scene::SceneFrame& frame, const SourceFrames* frames)
{
    return source_lost(frames, live_let_go_when_lost(frame));
}

} // namespace seventhslide::render
