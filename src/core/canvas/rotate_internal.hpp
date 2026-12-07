#pragma once

// Turning a point about a centre, for the canvas's hit testing and layout.
// Internal to src/core/canvas.

#include <cmath>
#include <numbers>

namespace seventhslide::canvas {

/// ``(x, y)`` turned ``degrees`` clockwise (y down) about ``(cx, cy)``.
inline void rotate_about(double cx, double cy, double degrees, double& x, double& y) noexcept
{
    if (degrees == 0.0) {
        return;
    }
    const double rad = degrees * (std::numbers::pi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    const double dx = x - cx;
    const double dy = y - cy;
    x = cx + dx * c - dy * s;
    y = cy + dx * s + dy * c;
}

}  // namespace seventhslide::canvas
