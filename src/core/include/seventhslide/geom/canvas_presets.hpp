#pragma once

// The canvas sizes with a name. Any other size, up to ``k_max_canvas``, is
// "Custom".

#include <seventhslide/geom/canvas.hpp>

#include <string>
#include <string_view>

namespace seventhslide::geom {

struct CanvasPreset {
    /// Its name, its shape left out: "1080p", "WUXGA".
    std::string_view name;
    /// What says its shape beside its name: "16:9", "Vertical".
    std::string_view shape;
    CanvasSize size;
    /// Offered in the menu whatever the canvas is.
    bool common = false;
};

/// The presets in menu order: by shape, largest first in each.
inline constexpr CanvasPreset k_canvas_presets[] = {
    {"4K", "16:9", {3840, 2160}, true},
    {"1440p", "16:9", {2560, 1440}},
    {"1080p", "16:9", {1920, 1080}, true},
    {"720p", "16:9", {1280, 720}, true},
    {"WUXGA", "16:10", {1920, 1200}, true},
    {"WXGA", "16:10", {1280, 800}},
    {"1080p", "4:3", {1440, 1080}},
    {"XGA", "4:3", {1024, 768}, true},
    {"4K", "Vertical", {2160, 3840}},
    {"1080p", "Vertical", {1080, 1920}, true},
    {"1080", "Square", {1080, 1080}},
};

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
