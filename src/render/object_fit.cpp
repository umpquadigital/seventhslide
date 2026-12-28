#include <seventhslide/render/object_fit.hpp>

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
        // A box need not land on whole pixels: the crop takes its exact aspect.
        const double scale = std::max(dest.width() / img_w, dest.height() / img_h);
        const double w = dest.width() / scale;
        const double h = dest.height() / scale;
        return {.source = QRectF((img_w - w) * 0.5, (img_h - h) * 0.5, w, h), .target = dest};
    }

    // contain (default): uniform scale = min(dw/iw, dh/ih), centered in dest
    const double scale = std::min(dest.width() / img_w, dest.height() / img_h);
    const double w = img_w * scale;
    const double h = img_h * scale;
    return {.source = whole,
            .target = QRectF(dest.x() + (dest.width() - w) * 0.5,
                             dest.y() + (dest.height() - h) * 0.5, w, h)};
}

QTransform turned_in_place(const QRectF& box, double degrees)
{
    QTransform turn;
    if (degrees != 0.0) {
        const QPointF middle = box.center();
        turn.translate(middle.x(), middle.y());
        turn.rotate(degrees);
        turn.translate(-middle.x(), -middle.y());
    }
    return turn;
}

} // namespace seventhslide::render
