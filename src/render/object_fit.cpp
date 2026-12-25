#include <seventhslide/render/object_fit.hpp>

#include <seventhslide/render/cover_fit.hpp>

#include <algorithm>

namespace seventhslide::render {

ObjectFitPlacement object_fit(std::string_view fit, int img_w, int img_h,
                              const QRectF& dest) noexcept
{
    if (img_w <= 0 || img_h <= 0 || !dest.isValid()) {
        return {};
    }
    const QRectF whole(0, 0, img_w, img_h);
    if (fit == "fill") {
        return {.source = whole, .target = dest};
    }
    if (fit == "cover") {
        const CoverSource crop = cover_source(img_w, img_h, dest.width(), dest.height());
        return {.source = QRectF(crop.src_x, crop.src_y, crop.src_w, crop.src_h), .target = dest};
    }

    // contain (default): uniform scale = min(dw/iw, dh/ih), centered in dest
    const double scale = std::min(dest.width() / img_w, dest.height() / img_h);
    const double w = img_w * scale;
    const double h = img_h * scale;
    return {.source = whole,
            .target = QRectF(dest.x() + (dest.width() - w) * 0.5,
                             dest.y() + (dest.height() - h) * 0.5, w, h)};
}

} // namespace seventhslide::render
