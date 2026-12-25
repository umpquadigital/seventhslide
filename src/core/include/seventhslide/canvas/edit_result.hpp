#pragma once

// What every canvas edit answers with, the z-order moves, and how an editor
// writes a geometry. Seam: plain C++20.

#include <string>
#include <utility>

namespace seventhslide::canvas {

struct EditResult {
    bool ok = true;
    std::string error;

    [[nodiscard]] static EditResult success() { return {}; }
    [[nodiscard]] static EditResult fail(std::string message)
    {
        return EditResult{false, std::move(message)};
    }

    explicit operator bool() const noexcept { return ok; }
};

enum class ZOrderOp {
    ToFront,
    Forward,
    Backward,
    ToBack,
};

enum class GeometryUnits {
    Exact,         ///< as given (Freeform)
    WholePixels,   ///< rounded (text themes project onto integer pixel fields)
};

}  // namespace seventhslide::canvas
