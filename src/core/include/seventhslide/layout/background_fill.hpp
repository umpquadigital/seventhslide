#pragma once

// What a background paints: a background theme's, or a slide's own in its
// place (a Freeform slide given a colour, an image or a theme's background).
// Plain C++20 (no Qt).

#include "seventhslide/model/transition.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::layout {

/// What a colour fill that names no colour paints.
inline constexpr std::string_view k_default_fill_color = "#000000";

/// What a background paints. ``Transparent`` lets the stack underneath show.
enum class BackgroundType {
    Transparent,
    Color,
    Image,
    Video,
};

/// ``transparent``, ``color``, ``image`` or ``video``: the stored
/// ``background_type``.
[[nodiscard]] std::string_view to_string(BackgroundType type) noexcept;

/// The type a stored ``background_type`` names. Missing, blank or unknown is
/// ``Transparent``, as paint draws it.
[[nodiscard]] BackgroundType background_type_from_string(std::string_view type) noexcept;

/// The fill of a theme, of a slide with its own, and of a frame.
struct BackgroundFill {
    /// ``Transparent`` unless the style names another.
    BackgroundType type = BackgroundType::Transparent;
    /// Solid fill, or the poster behind a video that has no frame yet.
    /// k_default_fill_color only when ``type`` is ``Color`` and the style has
    /// no color.
    /// A blank video poster stays blank.
    std::string color{k_default_fill_color};
    /// Empty unless ``type`` is ``Image``.
    std::string image;
    /// Empty unless ``type`` is ``Video``: a looping, muted ``/static/...``
    /// URL.
    std::string video;

    [[nodiscard]] bool operator==(const BackgroundFill&) const noexcept = default;
};

/**
 * The fill a background theme's ``style`` paints.
 *
 * ``nullopt`` when ``style`` is not an object. A missing, blank or unknown
 * ``background_type`` is ``Transparent``. k_default_fill_color is filled in
 * only when the type is ``Color`` and the color is missing or blank.
 */
[[nodiscard]] std::optional<BackgroundFill> background_fill_from_style(
    const nlohmann::json& style);

/// How a background theme's fill comes in: ``bg_enable_fade`` and
/// ``bg_fade_duration``.
struct BackgroundFade {
    bool enabled = false;
    int duration_ms = model::k_default_transition_ms;

    [[nodiscard]] bool operator==(const BackgroundFade&) const noexcept = default;
};

/// The fade a background theme's ``style`` names, its defaults for anything
/// it does not. The duration is truncated, as the painters read it.
[[nodiscard]] BackgroundFade background_fade_from_style(const nlohmann::json& style);

}  // namespace seventhslide::layout
