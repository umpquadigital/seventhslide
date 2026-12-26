#pragma once

// The object stack, one object or one step of a change at a time, and the
// Image-mode picture in its themed area. Distinct from background images
// (background_painter.hpp). Seam: Qt Gui.

#include "seventhslide/model/transition.hpp"
#include "seventhslide/render/background_painter.hpp"
#include "seventhslide/render/paint_context.hpp"
#include "seventhslide/scene/paint_order.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QSizeF>

#include <optional>

namespace seventhslide::render {

/// The picture a fill paints with, decoded, or null: nothing until the file
/// is in the cache.
[[nodiscard]] QImage fill_picture(const canvas::Fill& fill, const PaintContext& ctx);

/**
 * Paint ``frame.image`` into the themed image area when mode is Image.
 *
 * Geometry from ``frame.image->area`` (width / height <= 0 -> canvas).
 * Fit from ``frame.image->fit`` (contain/cover/fill). Skips when blank,
 * disabled (``area.enabled`` false), missing URL, or load failure.
 */
void paint_image_media(QPainter& painter,
                       const scene::SceneFrame& frame,
                       const PaintContext& ctx = {});

/// One object of a frame, of any type (design px), on a ``canvas`` big: a
/// theme's element and a Freeform deck's alike. What stands still of it is
/// kept in ``ctx.rasters``. It is as its builds leave it (one going by an exit
/// is gone), or with ``builds_at_ms``, as they have it that far into the
/// change into the frame.
/// ``ctx.now``, ``ctx.video_clock`` and ``ctx.clock_timers`` only reach a
/// clock. The caller sets the last two to the frame's own (``video_clock_of``,
/// ``SceneFrame::clock_timers``), and clips to the canvas.
void paint_scene_object(QPainter& painter,
                        const scene::SceneObject& obj,
                        const QSizeF& canvas,
                        const PaintContext& ctx,
                        std::optional<double> builds_at_ms = std::nullopt);

/// The object ``step`` of a change from ``outgoing`` to ``incoming``
/// (``scene::paint_order`` with objects shared by id) ``progress`` of the way
/// through it, each side's context its own frame's. An object both have
/// changes by the incoming one's transition, one leaving by its own or else
/// the slide's; one that builds plays its build. The painter is left clipped
/// to the canvas.
void paint_object_step(QPainter& painter,
                       const scene::PaintStep& step,
                       const scene::SceneFrame& outgoing,
                       const PaintContext& out_ctx,
                       const scene::SceneFrame& incoming,
                       const PaintContext& in_ctx,
                       double progress,
                       double elapsed_ms);

/// The ``share`` (0 to 1) of ``whole`` that a wipe from the ``from`` side has
/// uncovered.
[[nodiscard]] QRectF wiped_part(const QRectF& whole, model::TransitionDirection from, double share);

[[nodiscard]] bool scene_objects_have_ids(const scene::SceneFrame& frame);

} // namespace seventhslide::render
