#pragma once

// The canvas sizes an output is offered by name, and how a size is described.
//
// An output's canvas may be any size up to ``k_max_canvas``; these are the
// ones with a name (screens, projectors, portrait signs), in the order the
// Output window's menu lists them. The menu offers the ``common`` ones; the
// others are typed, and then shown by name. Any other size is "Custom".
//
// Plain C++20 (no Qt, no JSON).

#include <seventhslide/geom/canvas.hpp>

#include <string>
#include <string_view>

namespace seventhslide::geom {

/// The shapes the presets have.
enum class CanvasShape : unsigned char { Widescreen, Widescreen16x10, Standard, Vertical, Square };

/// A canvas size with a name.
struct CanvasPreset {
    /// Its name, its shape left out: "1080p", "WUXGA".
    std::string_view name;
    CanvasShape shape;
    CanvasSize size;
    /// Offered in the menu whatever the canvas is.
    bool common = false;
};

/// The presets in menu order: by shape, largest first in each.
inline constexpr CanvasPreset k_canvas_presets[] = {
    {"4K", CanvasShape::Widescreen, {3840, 2160}, true},
    {"1440p", CanvasShape::Widescreen, {2560, 1440}},
    {"1080p", CanvasShape::Widescreen, {1920, 1080}, true},
    {"720p", CanvasShape::Widescreen, {1280, 720}, true},
    {"WUXGA", CanvasShape::Widescreen16x10, {1920, 1200}, true},
    {"WXGA", CanvasShape::Widescreen16x10, {1280, 800}},
    {"1080p", CanvasShape::Standard, {1440, 1080}},
    {"XGA", CanvasShape::Standard, {1024, 768}, true},
    {"4K", CanvasShape::Vertical, {2160, 3840}},
    {"1080p", CanvasShape::Vertical, {1080, 1920}, true},
    {"1080", CanvasShape::Square, {1080, 1080}},
};

/// What says a preset's shape beside its name: "16:9", "Vertical".
[[nodiscard]] std::string_view canvas_shape_tag(CanvasShape shape) noexcept;

/// The preset's whole name, its shape after it: "1080p 16:9", "1080p Vertical".
[[nodiscard]] std::string canvas_preset_title(const CanvasPreset& preset);

/// The preset that is exactly ``size``, or null.
[[nodiscard]] const CanvasPreset* find_canvas_preset(CanvasSize size) noexcept;

/// ``size``'s shape as a ratio: its usual name when it is exactly one
/// ("16:9", "16:10", "4:3", "9:16"), else the width over the height to two
/// places ("2.37:1"). Empty when ``size`` is not valid.
[[nodiscard]] std::string canvas_aspect_label(CanvasSize size);

/// Why ``size`` cannot be an output's canvas, or empty when it can.
[[nodiscard]] std::string canvas_size_problem(CanvasSize size);

}  // namespace seventhslide::geom
