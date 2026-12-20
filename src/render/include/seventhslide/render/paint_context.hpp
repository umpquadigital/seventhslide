#pragma once

// What the element painters need besides the element itself.
//
// Seam: Qt Gui. Every field is optional; a default context paints text in
// Qt's own fonts, skips images and draws every element live.

#include "seventhslide/render/source_frames.hpp"

#include <QDateTime>
#include <QPainter>

namespace seventhslide::layout {
class QtFontFaces;
}

namespace seventhslide::render {

class BackgroundImageCache;
class EffectsCache;
class ElementRasterCache;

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
};

}  // namespace seventhslide::render
