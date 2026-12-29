#pragma once

// What a composite and its element painters need besides the frames.
//
// Every field is optional; a default context paints text in Qt's own fonts,
// skips images and draws every element live.

#include "seventhslide/render/source_frames.hpp"
#include "seventhslide/scene/clock_timers.hpp"

#include <QDateTime>
#include <QImage>
#include <QPainter>
#include <QRectF>

#include <functional>
#include <map>
#include <string>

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

/// How long the words of each box that scrolls have been going, in ms, by the
/// box's id.
using ScrollTimes = std::map<std::string, double, std::less<>>;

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
    /// Those of the frame being painted, set with ``video_clock``. A box not in
    /// it shows its words standing still.
    const ScrollTimes* scrolls = nullptr;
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
    /// Pictures drawn elsewhere, by source (source_frames.hpp).
    const SourceFrames* source_frames = nullptr;
    /// The picture to leave a hole for; null paints every one.
    VideoLayer* video_layer = nullptr;
};

}  // namespace seventhslide::render
