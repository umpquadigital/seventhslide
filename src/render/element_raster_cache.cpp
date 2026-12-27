#include <seventhslide/render/element_raster_cache.hpp>

#include <QPaintDevice>
#include <QRect>

#include <algorithm>
#include <functional>

namespace seventhslide::render {
namespace {

/// Larger than this on either side and an element draws live: a raster that
/// size would cost more memory than its copy saves.
constexpr int k_max_raster_side = 8192;

}  // namespace

ElementRasterCache::ElementRasterCache(std::size_t budget_bytes)
    : budget_bytes_(budget_bytes)
{
}

void ElementRasterCache::begin_pass()
{
    ++pass_;
    std::erase_if(entries_, [this](const Entry& entry) {
        if (entry.last_pass + k_keep_passes >= pass_) {
            return false;
        }
        bytes_ -= static_cast<std::size_t>(entry.raster.sizeInBytes());
        return true;
    });
}

std::optional<ElementRasterCache::Target> ElementRasterCache::target_for(
    const QPainter& painter, const ElementPlacement& placement) const
{
    // Another composition mode would make the copy differ from drawing
    // directly; so would an opacity, but for a lone picture on whole pixels.
    const bool translucent = painter.opacity() != 1.0;
    if ((translucent && (!placement.one_picture || painter.hasClipping()))
        || painter.compositionMode() != QPainter::CompositionMode_SourceOver) {
        return std::nullopt;
    }
    const QPaintDevice* device = painter.device();
    if (device == nullptr || placement.bounds.isEmpty()) {
        return std::nullopt;
    }
    const QTransform device_transform = painter.deviceTransform();
    if (device_transform.type() == QTransform::TxProject) {
        return std::nullopt;
    }
    const QRectF covered = device_transform.mapRect(placement.bounds);
    const QRect pixels = covered.toAlignedRect();
    // Off whole pixels the picture is antialiased, and rounds differently.
    if (translucent
        && (device_transform.type() > QTransform::TxScale || pixels.x() != covered.left()
            || pixels.y() != covered.top() || pixels.x() + pixels.width() != covered.right()
            || pixels.y() + pixels.height() != covered.bottom())) {
        return std::nullopt;
    }
    if (pixels.isEmpty() || pixels.width() > k_max_raster_side
        || pixels.height() > k_max_raster_side) {
        return std::nullopt;
    }
    Target target;
    target.origin = pixels.topLeft();
    target.size = pixels.size();
    // The layer differs from the painter only by a whole-pixel offset, which
    // is what keeps the raster identical to the direct draw.
    target.layer = device_transform * QTransform::fromTranslate(-pixels.x(), -pixels.y());
    target.dpr = device->devicePixelRatioF();
    target.hints = static_cast<int>(painter.renderHints());
    return target;
}

QImage ElementRasterCache::render(const Target& target,
                                  const std::function<void(QPainter&)>& paint) const
{
    QImage raster(target.size, QImage::Format_ARGB32_Premultiplied);
    raster.fill(Qt::transparent);
    raster.setDevicePixelRatio(target.dpr);
    QPainter painter(&raster);
    painter.setRenderHints(QPainter::RenderHints(target.hints));
    // Qt applies the device pixel ratio after the world transform.
    painter.setWorldTransform(target.layer
                              * QTransform::fromScale(1.0 / target.dpr, 1.0 / target.dpr));
    paint(painter);
    painter.end();
    return raster;
}

void ElementRasterCache::blit(QPainter& painter,
                              const Target& target,
                              const ElementPlacement& placement,
                              const QImage& raster)
{
    painter.save();
    if (placement.replace_clip) {
        placement.replace_clip(painter);
    }
    // One raster pixel per device pixel, at the painter's opacity: no
    // resampling. The raster is at full strength, so the opacity is applied
    // once, as the direct draw applies it.
    painter.resetTransform();
    painter.drawImage(QPointF(target.origin.x() / target.dpr, target.origin.y() / target.dpr),
                      raster);
    painter.restore();
}

void ElementRasterCache::insert(Entry entry)
{
    bytes_ += static_cast<std::size_t>(entry.raster.sizeInBytes());
    entries_.push_back(std::move(entry));
    // Over budget: release the rasters drawn longest ago, never the new one.
    while (bytes_ > budget_bytes_ && entries_.size() > 1) {
        const auto oldest = std::ranges::min_element(
            entries_.begin(), std::prev(entries_.end()), {}, &Entry::last_pass);
        bytes_ -= static_cast<std::size_t>(oldest->raster.sizeInBytes());
        entries_.erase(oldest);
    }
}

}  // namespace seventhslide::render
