#include <seventhslide/render/object_fit.hpp>

#include <seventhslide/render/cover_fit.hpp>

#include <algorithm>

namespace seventhslide::render {

ObjectFitPlacement object_fit(std::string_view fit,
                              int img_w,
                              int img_h,
                              double dest_x,
                              double dest_y,
                              double dest_w,
                              double dest_h) noexcept
{
    if (img_w <= 0 || img_h <= 0 || dest_w <= 0 || dest_h <= 0) {
        return {};
    }

    if (fit == "fill") {
        return {.src_w = static_cast<double>(img_w),
                .src_h = static_cast<double>(img_h),
                .dst_x = dest_x,
                .dst_y = dest_y,
                .dst_w = dest_w,
                .dst_h = dest_h};
    }

    if (fit == "cover") {
        const CoverSource crop = cover_source(img_w, img_h, dest_w, dest_h);
        return {.src_x = crop.src_x,
                .src_y = crop.src_y,
                .src_w = crop.src_w,
                .src_h = crop.src_h,
                .dst_x = dest_x,
                .dst_y = dest_y,
                .dst_w = dest_w,
                .dst_h = dest_h};
    }

    // contain (default): uniform scale = min(dw/iw, dh/ih), centered in dest
    const double scale = std::min(dest_w / img_w, dest_h / img_h);
    const double w = img_w * scale;
    const double h = img_h * scale;
    return {.src_w = static_cast<double>(img_w),
            .src_h = static_cast<double>(img_h),
            .dst_x = dest_x + (dest_w - w) * 0.5,
            .dst_y = dest_y + (dest_h - h) * 0.5,
            .dst_w = w,
            .dst_h = h};
}

} // namespace seventhslide::render
