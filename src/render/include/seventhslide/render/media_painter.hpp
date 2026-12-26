#pragma once

// A frame's media: where its area is, the black plate its picture is fitted
// into, and the video, web page or live source on it. The pictures are drawn
// elsewhere (a player, the app's page renderer, a receiver); this only places
// them. Image media goes through its raster first (image_painter.hpp).
// Seam: Qt Gui.

#include "seventhslide/render/paint_context.hpp"
#include "seventhslide/render/source_frames.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QImage>
#include <QPainter>
#include <QRectF>

#include <string_view>

namespace seventhslide::render {

/// The area ``frame``'s media paints in, in canvas pixels (see
/// SceneMediaArea::on_canvas); empty when its mode shows none or the media is
/// missing.
[[nodiscard]] QRectF media_area_rect(const scene::SceneFrame& frame);

/// Fill ``area`` black and draw ``picture`` fitted into it (``fit``, as
/// ``object_fit`` takes it), or the plate alone for null. With ``layer``, as
/// ``paint_video_picture``.
void paint_plate(QPainter& painter,
                 const QRectF& area,
                 const QImage* picture,
                 std::string_view fit,
                 VideoLayer* layer = nullptr);

/**
 * Paint ``frame``'s video, web page or live source: a black plate over its
 * area with the source's latest picture (``PaintContext::source_frames``)
 * fitted into it, a video and a live source contained, a page by its ``fit``.
 * With no picture yet (still loading, not found), the plate alone.
 *
 * Paints nothing for a blank frame, for another mode, when the theme places no
 * area for it (``SceneMediaArea::enabled``), for a video with no url, or for a
 * live source shown clear (``live_shown_clear``).
 */
void paint_source_media(QPainter& painter,
                        const scene::SceneFrame& frame,
                        const PaintContext& ctx = {});

/// Draw ``source`` of a ``picture`` that moves over ``dest``, or leave a hole
/// there when it is ``layer``'s.
void paint_video_picture(QPainter& painter,
                         const QRectF& dest,
                         const QImage& picture,
                         const QRectF& source,
                         VideoLayer* layer);

/// The live source ``frame`` lets go of once its signal is lost
/// (SceneLiveMedia::clear_when_lost); empty for any other frame. Points into
/// ``frame``.
[[nodiscard]] std::string_view live_let_go_when_lost(const scene::SceneFrame& frame);

/// Whether ``frame`` is a live source shown clear in ``frames``: its signal
/// lost, and its theme letting go of it then. Neither its picture nor its
/// background paints, so the stacks beneath show; the frame's other objects
/// do. One whose theme does not let go paints its last picture.
[[nodiscard]] bool live_shown_clear(const scene::SceneFrame& frame, const SourceFrames* frames);

} // namespace seventhslide::render
