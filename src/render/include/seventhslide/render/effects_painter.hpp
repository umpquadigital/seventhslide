#pragma once

// Shadows, glows and soft edges round what another painter draws, and the
// blur they are made of.
//
// An effect is derived from the element's own pixels: the body is drawn into
// a layer at device resolution, its coverage is blurred, tinted and offset
// for a shadow, blurred and tinted for a glow, or turned into a mask that
// fades the body's edge. Everything happens in device pixels through the
// painter's own transform, so a raster of the element (ElementRasterCache)
// and a direct draw agree exactly, and the stage's zoom scales an effect as
// it scales the box.
//
// Seam: Qt Gui.

#include "seventhslide/canvas/parts.hpp"

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QRectF>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace seventhslide::render {

/// ``image``'s coverage: its alpha as an 8-bit grey image. What an effect is
/// made of; one channel, so a blur costs a quarter of a colour one.
[[nodiscard]] QImage coverage_of(const QImage& image);

/// ``coverage`` (8-bit grey) blurred by ``radius`` pixels: three box blurs,
/// close to a Gaussian of that spread, with nothing past the edges. A radius
/// under half a pixel gives the image back.
[[nodiscard]] QImage blurred_coverage(const QImage& coverage, double radius);

/// ``coverage`` (times ``gain``, clipped) as ``color``, premultiplied: what a
/// shadow or a glow paints.
[[nodiscard]] QImage tinted_coverage(const QImage& coverage, const QColor& color, double gain = 1.0);

/// What a body's effects are made with, in device pixels.
struct EffectsLook {
    /// Invalid for none.
    QColor shadow;
    double shadow_blur = 0.0;
    /// Invalid for none.
    QColor glow;
    double glow_size = 0.0;
    double soft_edge = 0.0;

    [[nodiscard]] bool operator==(const EffectsLook&) const = default;
};

/// A body's effects, each the size of its layer: null where it has none.
struct EffectsPictures {
    QImage shadow;
    QImage glow;
    /// Half at the body's edge and whole inside it: what the edge fades by.
    QImage soft_edge_mask;
};

/**
 * The effects of elements drawn live lately: a playing video's shadow, or an
 * object's through its fade. Found by the body's coverage, compared whole, so
 * nothing needs invalidating: another slide, size or shape is another coverage.
 *
 * Use from the thread that paints with it.
 */
class EffectsCache {
public:
    /// Kept while unused for this many composites: enough for an output's
    /// destinations of different sizes to take turns.
    static constexpr std::uint64_t k_keep_passes = 8;
    static constexpr std::size_t k_default_budget_bytes = 128u * 1024u * 1024u;

    explicit EffectsCache(std::size_t budget_bytes = k_default_budget_bytes);

    /// A composite starts: effects not drawn in the last ``k_keep_passes``
    /// composites are released.
    void begin_pass();
    /// The composite is done. One that drew no effects live has none to keep
    /// for the next, which may be long in coming: all are released.
    void end_pass();

    /// The effects ``look`` gives a body of ``coverage``: kept ones, or made
    /// now and kept if they fit the budget. Nothing in use is let go for
    /// them, so a slide with more than fits still keeps what did.
    [[nodiscard]] EffectsPictures effects_of(const QImage& coverage, const EffectsLook& look);

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }
    /// Effects made / found kept, since construction.
    [[nodiscard]] std::uint64_t misses() const noexcept { return misses_; }
    [[nodiscard]] std::uint64_t hits() const noexcept { return hits_; }

private:
    struct Entry {
        QImage coverage;
        EffectsLook look;
        EffectsPictures pictures;
        std::size_t bytes = 0;
        std::uint64_t last_pass = 0;
    };

    std::size_t budget_bytes_;
    std::size_t bytes_ = 0;
    std::uint64_t pass_ = 0;
    /// Effects were asked for in this composite, kept or not.
    bool drew_live_ = false;
    std::uint64_t misses_ = 0;
    std::uint64_t hits_ = 0;
    std::vector<Entry> entries_;
};

/**
 * Draw ``body`` with ``effects`` round it: its shadow, its glow, then the body
 * with its soft edge. ``bounds`` is what the body covers in the painter's
 * coordinates; the effects reach past it by canvas::effects_reach (in the
 * same units), which the caller's clip and raster bounds allow for. A shadow
 * falls at its angle on the slide whatever the body's turn. With no effect on,
 * ``body`` is drawn directly. ``kept``, for an element drawn live on every
 * frame, keeps its effects between them; the pixels are the same without.
 */
void paint_with_effects(QPainter& painter, const canvas::Effects& effects, const QRectF& bounds,
                        const std::function<void(QPainter&)>& body, EffectsCache* kept = nullptr);

/// ``body`` (words) over its text shadow, when ``shadow`` is on. ``kept`` as
/// for ``paint_with_effects``.
void paint_with_text_shadow(QPainter& painter, const canvas::Shadow& shadow, const QRectF& bounds,
                            const std::function<void(QPainter&)>& body,
                            EffectsCache* kept = nullptr);

}  // namespace seventhslide::render
