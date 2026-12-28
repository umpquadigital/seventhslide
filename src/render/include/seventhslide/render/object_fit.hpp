#pragma once

// CSS ``object-fit`` placement math.
// ``contain`` / ``cover`` / ``fill`` into a destination rect; and what turns a
// box in its place.

#include <QRectF>
#include <QTransform>

#include <string_view>

namespace seventhslide::render {

/// The part of a picture to draw (in its own pixels) and where it goes. Both
/// are empty when there is nothing to draw.
struct ObjectFitPlacement {
    QRectF source;
    QRectF target;
};

/**
 * Place an ``img_w`` x ``img_h`` picture into ``dest`` using CSS object-fit.
 *
 * - ``contain`` - letterbox inside dest (default / unknown)
 * - ``cover`` - fill dest, crop centered source
 * - ``fill`` - stretch to dest (may distort)
 *
 * Zero / negative dims -> empty placement.
 */
[[nodiscard]] ObjectFitPlacement object_fit(std::string_view fit, int img_w, int img_h,
                                            const QRectF& dest) noexcept;

/// What turns ``box`` ``degrees`` clockwise about its middle; the identity for
/// none.
[[nodiscard]] QTransform turned_in_place(const QRectF& box, double degrees);

} // namespace seventhslide::render
