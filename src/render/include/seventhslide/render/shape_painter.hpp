#pragma once

// The one painter that fills and strokes a shape's outline, or a box's frame,
// from an object's fill and line parts. Shared by audience windows,
// thumbnails, and the editor canvas item so a shape, or a text box's frame,
// looks identical everywhere. Geometry itself lives in core (geom/shape_path);
// what paints is canvas::Fill and canvas::Line.

#include "seventhslide/canvas/object.hpp"
#include "seventhslide/geom/shape_path.hpp"

#include <QImage>
#include <QPainter>
#include <QPen>
#include <QRectF>

namespace seventhslide::render {

class EffectsCache;

/// The pen ``line`` paints with: its colour, its width times ``scale`` (the
/// stage's zoom; 1 on an output), and its dash as Qt's patterns, which are in
/// pen widths so a dash keeps its look at any width. Mitred joins, capped so a
/// star's inner vertex does not spike far outside its box.
[[nodiscard]] QPen line_pen(const canvas::Line& line, double scale = 1.0);

/// The frame behind a box's words: ``rect`` filled and outlined from
/// ``fill`` and ``line`` (``picture`` is a picture fill's, decoded), with
/// ``effects`` round it. What a text box's object, a theme's body box and
/// the stage's frame item all paint. ``kept`` as for ``paint_with_effects``.
void paint_rect_frame(QPainter& painter, const QRectF& rect, const canvas::Fill& fill,
                      const canvas::Line& line, const canvas::Effects& effects,
                      const QImage* picture = nullptr, EffectsCache* kept = nullptr);

/// How far a line reaches past the outline it is centred on: twice its
/// width, for a mitre (the miter limit is four half-widths).
[[nodiscard]] double line_reach(const canvas::Line& line) noexcept;

/// How far an object's line reaches past its box: ``line_reach``, or for an
/// open outline with an arrowhead or dot, what that can take beyond its end.
[[nodiscard]] double shape_reach(geom::ShapeKind kind, const geom::ShapeAdjust& adjust,
                                 const canvas::Line& line) noexcept;

/// The outline of ``kind`` inside ``(0, 0, w, h)``, filled and stroked from
/// an object's fill and line; an open one takes no fill and has the line's
/// ends. ``picture`` is the fill's picture, decoded, when it is one (null
/// paints nothing for a picture fill).
void paint_shape_outline(QPainter& painter, geom::ShapeKind kind, double w, double h,
                         const geom::ShapeAdjust& adjust, const canvas::Fill& fill,
                         const canvas::Line& line, double line_scale = 1.0,
                         const QImage* picture = nullptr);

} // namespace seventhslide::render
