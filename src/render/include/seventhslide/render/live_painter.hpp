#pragma once

// Live-source content painter: the source's latest picture, contained in the
// theme's Video area over a black plate, as a video is. Once its signal is
// lost it paints its last picture, or, when its theme says so
// (SceneLiveMedia::clear_when_lost), nothing; the compositor then leaves out
// its frame's black background too, so the stacks beneath show. Seam: Qt Gui.

#include "seventhslide/render/source_frames.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QPainter>
#include <QRectF>

#include <string_view>

namespace seventhslide::render {

/// The live source's area in canvas pixels (see SceneMediaArea::on_canvas).
[[nodiscard]] QRectF live_area_rect(const scene::SceneFrame& frame);

/// The live source ``frame`` lets go of once its signal is lost
/// (SceneLiveMedia::clear_when_lost); empty for any other frame. Points into
/// ``frame``.
[[nodiscard]] std::string_view live_let_go_when_lost(const scene::SceneFrame& frame);

/// Whether ``frame`` is a live source shown clear in ``frames``: its signal
/// lost, and its theme letting go of it then. Neither its picture nor its
/// background paints; the frame's other objects do.
[[nodiscard]] bool live_shown_clear(const scene::SceneFrame& frame, const SourceFrames* frames);

/// Paint ``frame.live`` when the frame is a live source. Skips when blank,
/// when the theme places no Video area, or when the source is shown clear; a
/// source with no picture yet (not found, or no receiver) paints the plate
/// alone.
void paint_live_media(QPainter& painter, const scene::SceneFrame& frame,
                      const SourceFrames* frames);

} // namespace seventhslide::render
