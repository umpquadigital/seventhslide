#include "seventhslide/render/effects_painter.hpp"

#include "seventhslide/render/css_color.hpp"

#include <QPaintDevice>
#include <QPoint>
#include <QRect>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <vector>

namespace seventhslide::render {
namespace {

/// The longest side of a layer, in pixels.
constexpr int k_max_side = 8192;

/// The means of ``sums``, each of ``span`` pixels, to the nearest whole
/// number. Exact for an odd ``span`` and rows and columns of ``k_max_side``
/// pixels at most: a float holds every such sum, and no mean lies as near to a
/// half as the product's own rounding.
void write_means(const std::vector<int>& sums, int span, uchar* out)
{
    const float inverse = 1.0F / static_cast<float>(span);
    const int* in = sums.data();
    const std::size_t count = sums.size();
    for (std::size_t x = 0; x < count; ++x) {
        out[x] = static_cast<uchar>(static_cast<int>(static_cast<float>(in[x]) * inverse + 0.5F));
    }
}

/// One box blur of half-width ``w`` along the rows of ``src`` (8-bit grey)
/// into ``dst``, nothing past the edges.
void box_blur_rows(const QImage& src, QImage& dst, int w)
{
    const int width = src.width();
    const int height = src.height();
    std::vector<int> sums(static_cast<std::size_t>(width));
    for (int y = 0; y < height; ++y) {
        const uchar* in = src.constScanLine(y);
        int sum = 0;
        for (int x = 0; x <= std::min(w, width - 1); ++x) {
            sum += in[x];
        }
        for (int x = 0; x < width; ++x) {
            sums[static_cast<std::size_t>(x)] = sum;
            const int leaving = x - w;
            const int entering = x + w + 1;
            if (leaving >= 0) {
                sum -= in[leaving];
            }
            if (entering < width) {
                sum += in[entering];
            }
        }
        write_means(sums, 2 * w + 1, dst.scanLine(y));
    }
}

/// The same down the columns.
void box_blur_columns(const QImage& src, QImage& dst, int w)
{
    const int width = src.width();
    const int height = src.height();
    std::vector<int> sum(static_cast<std::size_t>(width), 0);
    for (int y = 0; y <= std::min(w, height - 1); ++y) {
        const uchar* in = src.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            sum[static_cast<std::size_t>(x)] += in[x];
        }
    }
    for (int y = 0; y < height; ++y) {
        write_means(sum, 2 * w + 1, dst.scanLine(y));
        const int leaving = y - w;
        const int entering = y + w + 1;
        if (leaving >= 0) {
            const uchar* in = src.constScanLine(leaving);
            for (int x = 0; x < width; ++x) {
                sum[static_cast<std::size_t>(x)] -= in[x];
            }
        }
        if (entering < height) {
            const uchar* in = src.constScanLine(entering);
            for (int x = 0; x < width; ++x) {
                sum[static_cast<std::size_t>(x)] += in[x];
            }
        }
    }
}

/// The smallest rectangle round every pixel of ``coverage`` (8-bit gray) that
/// is not 0; empty when all are.
[[nodiscard]] QRect ink_of(const QImage& coverage)
{
    QRect ink;
    for (int y = 0; y < coverage.height(); ++y) {
        const uchar* line = coverage.constScanLine(y);
        const uchar* end = line + coverage.width();
        const auto inked = [](uchar level) { return level != 0; };
        const uchar* first = std::find_if(line, end, inked);
        if (first != end) {
            const uchar* last = end - 1;
            while (!inked(*last)) {
                --last;
            }
            ink |= QRect(QPoint(static_cast<int>(first - line), y),
                         QPoint(static_cast<int>(last - line), y));
        }
    }
    return ink;
}

/// A layer of the painter's device pixels under ``bounds``, painted through
/// the painter's own transform; copied back at the same device origin.
struct Layer {
    QImage image;
    QPoint origin;
    double dpr = 1.0;
    /// Device pixels per painter unit.
    double scale = 1.0;
};

[[nodiscard]] std::optional<Layer> render_layer(const QPainter& painter, const QRectF& bounds,
                                                const std::function<void(QPainter&)>& body)
{
    const QPaintDevice* device = painter.device();
    if (device == nullptr || bounds.isEmpty()) {
        return std::nullopt;
    }
    const QTransform device_transform = painter.deviceTransform();
    const QRectF covered = device_transform.mapRect(bounds);
    const int left = static_cast<int>(std::floor(covered.left()));
    const int top = static_cast<int>(std::floor(covered.top()));
    const int right = static_cast<int>(std::ceil(covered.right()));
    const int bottom = static_cast<int>(std::ceil(covered.bottom()));
    const QSize size(right - left, bottom - top);
    if (size.isEmpty() || size.width() > k_max_side || size.height() > k_max_side) {
        return std::nullopt;
    }
    Layer layer;
    layer.origin = QPoint(left, top);
    layer.dpr = device->devicePixelRatioF();
    layer.scale = std::hypot(device_transform.m11(), device_transform.m12());
    layer.image = QImage(size, QImage::Format_ARGB32_Premultiplied);
    layer.image.fill(Qt::transparent);
    layer.image.setDevicePixelRatio(layer.dpr);
    QPainter p(&layer.image);
    p.setRenderHints(painter.renderHints());
    p.setWorldTransform(device_transform * QTransform::fromTranslate(-left, -top)
                        * QTransform::fromScale(1.0 / layer.dpr, 1.0 / layer.dpr));
    body(p);
    p.end();
    return layer;
}

/// ``image`` onto the painter at device point ``origin`` plus ``offset``
/// device pixels, at the painter's opacity.
void blit(QPainter& painter, const Layer& layer, const QImage& image, QPointF offset = {})
{
    painter.save();
    painter.resetTransform();
    painter.drawImage(QPointF((layer.origin.x() + offset.x()) / layer.dpr,
                              (layer.origin.y() + offset.y()) / layer.dpr),
                      image);
    painter.restore();
}

/// The shadow's offset in device pixels: at its angle on the slide, whatever
/// the body's own turn.
[[nodiscard]] QPointF shadow_offset(const canvas::Shadow& shadow, double scale)
{
    const double radians = shadow.angle * std::numbers::pi / 180.0;
    return {std::cos(radians) * shadow.distance * scale, std::sin(radians) * shadow.distance * scale};
}

/// The narrowest blur that changes a pixel.
constexpr double k_min_blur = 0.5;

/// Keep as much of ``body`` as ``mask`` (``EffectsPictures::soft_edge_mask``)
/// says.
void fade_edge(QImage& body, const QImage& mask)
{
    // The blurred coverage is half at the edge and whole a blur's width in:
    // that ramp, stretched, is how much of the body stays.
    for (int y = 0; y < body.height(); ++y) {
        const uchar* m = mask.constScanLine(y);
        auto* px = reinterpret_cast<QRgb*>(body.scanLine(y));
        for (int x = 0; x < body.width(); ++x) {
            const double keep = std::clamp((m[x] / 255.0 - 0.5) * 2.0, 0.0, 1.0);
            if (keep >= 1.0) {
                continue;
            }
            const QRgb p = px[x];
            px[x] = qRgba(static_cast<int>(qRed(p) * keep + 0.5),
                          static_cast<int>(qGreen(p) * keep + 0.5),
                          static_cast<int>(qBlue(p) * keep + 0.5),
                          static_cast<int>(qAlpha(p) * keep + 0.5));
        }
    }
}

[[nodiscard]] EffectsPictures make_effects(const QImage& coverage, const EffectsLook& look)
{
    EffectsPictures out;
    if (look.shadow.isValid()) {
        out.shadow = tinted_coverage(blurred_coverage(coverage, look.shadow_blur), look.shadow);
    }
    if (look.glow.isValid()) {
        // The halo reaches ``size`` out: a blur that wide, lifted so the
        // near part is the glow's full colour.
        out.glow = tinted_coverage(blurred_coverage(coverage, look.glow_size), look.glow, 2.5);
    }
    if (look.soft_edge >= k_min_blur) {
        out.soft_edge_mask = blurred_coverage(coverage, look.soft_edge);
    }
    return out;
}

void paint_with(QPainter& painter, const canvas::Shadow& shadow, const canvas::Glow& glow,
                double soft_edge, const QRectF& bounds,
                const std::function<void(QPainter&)>& body, EffectsCache* kept)
{
    EffectsLook look;
    if (shadow.on) {
        look.shadow = css_color(shadow.color);
    }
    if (glow.on) {
        look.glow = css_color(glow.color);
    }
    if (!look.shadow.isValid() && !look.glow.isValid() && soft_edge <= 0.0) {
        body(painter);
        return;
    }
    canvas::Effects reach_of;
    reach_of.shadow = shadow;
    reach_of.glow = glow;
    const double reach = canvas::effects_reach(reach_of) + 1.0;
    auto layer = render_layer(painter, bounds.adjusted(-reach, -reach, reach, reach), body);
    if (!layer) {
        body(painter);
        return;
    }
    if (look.shadow.isValid()) {
        look.shadow_blur = shadow.blur * layer->scale;
    }
    if (look.glow.isValid()) {
        look.glow_size = glow.size * layer->scale;
    }
    look.soft_edge = soft_edge * layer->scale;
    if (!look.shadow.isValid() && !look.glow.isValid() && look.soft_edge < k_min_blur) {
        blit(painter, *layer, layer->image);
        return;
    }
    const QImage coverage = coverage_of(layer->image);
    const EffectsPictures effects =
        kept != nullptr ? kept->effects_of(coverage, look) : make_effects(coverage, look);
    if (!effects.shadow.isNull()) {
        blit(painter, *layer, effects.shadow, shadow_offset(shadow, layer->scale));
    }
    if (!effects.glow.isNull()) {
        blit(painter, *layer, effects.glow);
    }
    if (!effects.soft_edge_mask.isNull()) {
        fade_edge(layer->image, effects.soft_edge_mask);
    }
    blit(painter, *layer, layer->image);
}

}  // namespace

QImage coverage_of(const QImage& image)
{
    QImage out(image.size(), QImage::Format_Grayscale8);
    out.setDevicePixelRatio(image.devicePixelRatio());
    const QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < src.height(); ++y) {
        const auto* in = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        uchar* px = out.scanLine(y);
        for (int x = 0; x < src.width(); ++x) {
            px[x] = static_cast<uchar>(qAlpha(in[x]));
        }
    }
    return out;
}

QImage blurred_coverage(const QImage& coverage, double radius)
{
    if (coverage.isNull() || radius < k_min_blur) {
        return coverage;
    }
    const QImage whole = coverage.convertToFormat(QImage::Format_Grayscale8);
    const QRect ink = ink_of(whole);
    if (ink.isEmpty()) {
        return whole;
    }
    // Three box blurs approximate a Gaussian; their half-width is chosen so
    // the spread is about ``radius``.
    const int w = std::max(1, static_cast<int>(std::lround(radius * 0.6)));
    // They spread the ink three half-widths at most: past that all stays 0.
    const int spread = 3 * w;
    const QRect area = ink.adjusted(-spread, -spread, spread, spread) & whole.rect();
    const QImage src = area == whole.rect() ? whole : whole.copy(area);
    QImage tmp(src.size(), QImage::Format_Grayscale8);
    QImage out(src.size(), QImage::Format_Grayscale8);
    for (int pass = 0; pass < 3; ++pass) {
        box_blur_rows(pass == 0 ? src : out, tmp, w);
        box_blur_columns(tmp, out, w);
    }
    if (area != whole.rect()) {
        out = out.copy(QRect(-area.topLeft(), whole.size()));  // 0 past ``area``
    }
    out.setDevicePixelRatio(whole.devicePixelRatio());
    return out;
}

QImage tinted_coverage(const QImage& coverage, const QColor& color, double gain)
{
    const QImage src = coverage.convertToFormat(QImage::Format_Grayscale8);
    QImage out(src.size(), QImage::Format_ARGB32_Premultiplied);
    out.setDevicePixelRatio(src.devicePixelRatio());
    // One colour per coverage level, looked up.
    QRgb table[256];
    const double cr = color.redF();
    const double cg = color.greenF();
    const double cb = color.blueF();
    const double ca = color.alphaF();
    for (int i = 0; i < 256; ++i) {
        const double a = std::clamp(i / 255.0 * gain, 0.0, 1.0) * ca;
        table[i] = qRgba(static_cast<int>(cr * a * 255.0 + 0.5),
                         static_cast<int>(cg * a * 255.0 + 0.5),
                         static_cast<int>(cb * a * 255.0 + 0.5), static_cast<int>(a * 255.0 + 0.5));
    }
    for (int y = 0; y < src.height(); ++y) {
        const uchar* in = src.constScanLine(y);
        auto* px = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < src.width(); ++x) {
            px[x] = table[in[x]];
        }
    }
    return out;
}

EffectsCache::EffectsCache(std::size_t budget_bytes)
    : budget_bytes_(budget_bytes)
{
}

void EffectsCache::begin_pass()
{
    ++pass_;
    drew_live_ = false;
    std::erase_if(entries_, [this](const Entry& entry) {
        if (entry.last_pass + k_keep_passes >= pass_) {
            return false;
        }
        bytes_ -= entry.bytes;
        return true;
    });
}

void EffectsCache::end_pass()
{
    if (!drew_live_) {
        entries_.clear();
        bytes_ = 0;
    }
}

EffectsPictures EffectsCache::effects_of(const QImage& coverage, const EffectsLook& look)
{
    drew_live_ = true;
    for (auto& entry : entries_) {
        // QImage's == leaves out the device pixel ratio, which the effects'
        // pictures carry too.
        if (entry.look == look && entry.coverage.devicePixelRatio() == coverage.devicePixelRatio()
            && entry.coverage == coverage) {
            entry.last_pass = pass_;
            ++hits_;
            return entry.pictures;
        }
    }
    ++misses_;
    EffectsPictures made = make_effects(coverage, look);
    const auto bytes =
        static_cast<std::size_t>(coverage.sizeInBytes() + made.shadow.sizeInBytes()
                                 + made.glow.sizeInBytes() + made.soft_edge_mask.sizeInBytes());
    if (bytes <= budget_bytes_ - bytes_) {
        entries_.push_back(Entry{coverage, look, made, bytes, pass_});
        bytes_ += bytes;
    }
    return made;
}

void paint_with_effects(QPainter& painter, const canvas::Effects& effects, const QRectF& bounds,
                        const std::function<void(QPainter&)>& body, EffectsCache* kept)
{
    paint_with(painter, effects.shadow, effects.glow, effects.soft_edge, bounds, body, kept);
}

void paint_with_text_shadow(QPainter& painter, const canvas::Shadow& shadow, const QRectF& bounds,
                            const std::function<void(QPainter&)>& body, EffectsCache* kept)
{
    paint_with(painter, shadow, canvas::Glow{}, 0.0, bounds, body, kept);
}

}  // namespace seventhslide::render
