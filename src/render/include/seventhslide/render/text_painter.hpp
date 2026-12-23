#pragma once

// Text / overlay painter.
// Runs with align / valign / clip / opacity; overlay boxes; basic chord cells.
// Seam: Qt Gui (QPainter). Call in design-canvas coordinates (after canvas fit).
//
// Every text block (a text box, an overlay box, a clock) is one element: with
// ``ctx.rasters`` it is drawn once and copied while it is unchanged (see
// element_raster_cache.hpp).

#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/render/paint_context.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QDateTime>
#include <QPainter>

#include <optional>
#include <string>

namespace seventhslide::render {

/**
 * Paint primary lyrics / bible ``text`` into ``painter`` (design px).
 *
 * Each line is drawn where its ``metrics`` put it (a built frame measured it
 * once, see scene::lay_out_frame_text); a line without them is measured here
 * by the same function. ``ctx.faces`` selects the resolved family's real
 * weight/slant (or Qt synthesis when no styled file exists). Do not
 * double-draw to fake bold.
 */
void paint_text_content(QPainter& painter,
                        const scene::SceneTextContent& text,
                        const PaintContext& ctx = {});

/// One overlay box: a theme text element, a title slide's box, a Freeform
/// text object, a clock. Painted from its ``layout``; a box without one (a
/// clock, a hand-built box) is laid out here by layout::lay_out_overlay, the
/// function scene build uses.
void paint_overlay_box(QPainter& painter,
                       const layout::OverlayBox& box,
                       const PaintContext& ctx = {});

/// What a clock object shows at one moment.
struct ClockFace {
    /// Empty for a countdown whose video has no length to count.
    std::string text;
    /// The color its text has for now; empty for the object's own.
    std::string color;
};

/// What ``clock`` shows at ``ctx.now`` (invalid = the current time): the time,
/// what is left of the video it shows with (``ctx.video_clock``), or the timer
/// it follows (``ctx.clock_timers``). Without those two it is a sample, so a
/// designer has something to place. None when it shows nothing, its frame
/// included: a timer that is not there, or hidden at its end.
[[nodiscard]] std::optional<ClockFace> clock_face(const canvas::Object& clock,
                                                  const PaintContext& ctx = {});

/**
 * One clock object (design px), showing ``face``.
 *
 * The time lays out inside the object's box like any other text, so align,
 * vertical align and a resize all behave.
 */
void paint_clock_object(QPainter& painter,
                        const canvas::Object& clock,
                        const ClockFace& face,
                        const PaintContext& ctx = {});

/// True when ``frame`` (or a stack under it) shows a clock object, whose text is
/// only known at paint time and so needs a repaint even when the frame is unchanged.
[[nodiscard]] bool scene_frame_has_clock(const scene::SceneFrame& frame);

/// In how long a clock on ``frame`` (or a stack under it) changes what it
/// shows, from ``now``: 1 to 1000 ms. None when it shows no clock.
[[nodiscard]] std::optional<int> next_clock_change_ms(const scene::SceneFrame& frame,
                                                      const QDateTime& now);

}  // namespace seventhslide::render
