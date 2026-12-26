#pragma once

// What the element painters need besides the element itself.
//
// Seam: Qt Gui. Every field is optional; a default context paints text in
// Qt's own fonts, skips images and draws every element live.

#include "seventhslide/render/source_frames.hpp"
#include "seventhslide/scene/clock_timers.hpp"

#include <QDateTime>
#include <QImage>
#include <QPainter>
#include <QRectF>

namespace seventhslide::layout {
class QtFontFaces;
}

namespace seventhslide::render {

class BackgroundImageCache;
class EffectsCache;
class ElementRasterCache;

/// The picture of a video, a web page or a live source that is not painted but
/// left a transparent hole for: a window draws it there itself, under what is
/// painted (``PresenterView``).
struct VideoLayer {
    /// That picture, by where it is; none for null.
    const QImage* picture = nullptr;
    /// The hole, in the paint device's pixels, and the part of the picture
    /// that goes there. Written as the hole is made.
    QRectF target;
    QRectF source;
};

struct PaintContext {
    /// Decoded pictures (backgrounds, image objects, image media).
    BackgroundImageCache* cache = nullptr;
    /// The resolved font faces layout measured with.
    const layout::QtFontFaces* faces = nullptr;
    /// What a wall clock shows. Invalid = the current time.
    QDateTime now;
    /// What a countdown clock counts down: the clock of the video in the
    /// frame being painted (``video_clock_of`` that frame in
    /// ``source_frames``; the compositor sets it for each frame it paints).
    const SourceClock* video_clock = nullptr;
    /// What a clock that follows a timer reads: the timers of the frame being
    /// painted (``SceneFrame::clock_timers``, set with ``video_clock``). Null
    /// has it show a sample.
    const scene::ClockTimers* clock_timers = nullptr;
    /// Rasters of elements already drawn, reused while they are unchanged.
    /// Null draws every element live.
    ElementRasterCache* rasters = nullptr;
    /// The effects of elements drawn live on every frame, reused while their
    /// shape is the same. Null makes them each time.
    EffectsCache* effects = nullptr;
    /// ``effects`` while ``painter`` fades a still element, which is then drawn
    /// live on every frame. At full strength its raster holds its effects.
    [[nodiscard]] EffectsCache* fading_effects(const QPainter& painter) const
    {
        return painter.opacity() < 1.0 ? effects : nullptr;
    }
    /// Pictures drawn elsewhere, by source: video items, web pages, live
    /// sources and video objects (``scene::video_object_key``).
    const SourceFrames* source_frames = nullptr;
    /// The picture to leave a hole for; null paints every one.
    VideoLayer* video_layer = nullptr;
};

}  // namespace seventhslide::render
