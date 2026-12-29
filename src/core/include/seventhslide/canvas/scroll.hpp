#pragma once

// How a text box's words scroll through it.

#include "seventhslide/canvas/enum_names.hpp"
#include "seventhslide/canvas/property_value.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace seventhslide::canvas {

/// The way the words go.
enum class ScrollDirection : std::uint8_t {
    Left,
    Right,
    Up,
    Down,
};

inline constexpr util::Named<ScrollDirection> k_scroll_directions[] = {
    {ScrollDirection::Left, "left"},
    {ScrollDirection::Right, "right"},
    {ScrollDirection::Up, "up"},
    {ScrollDirection::Down, "down"},
};
[[nodiscard]] constexpr const auto& enum_names(ScrollDirection) noexcept
{
    return k_scroll_directions;
}

/// Where the words are as they set off.
enum class ScrollStart : std::uint8_t {
    /// Just out of the box, on the side they come in from.
    Outside,
    /// In the box, their front at the side they leave by.
    Inside,
};

inline constexpr util::Named<ScrollStart> k_scroll_starts[] = {
    {ScrollStart::Outside, "outside"},
    {ScrollStart::Inside, "inside"},
};
[[nodiscard]] constexpr const auto& enum_names(ScrollStart) noexcept { return k_scroll_starts; }

/// Canvas pixels a second.
inline constexpr Range k_scroll_speed_range{10.0, 2000.0};
/// Canvas pixels.
inline constexpr Range k_scroll_distance_range{0.0, 4000.0};

struct Scroll {
    bool on = false;
    ScrollDirection direction = ScrollDirection::Left;
    ScrollStart start = ScrollStart::Outside;
    double speed = 200.0;
    /// The words come round again, ``distance`` behind their own end. Off, they
    /// go through once.
    bool repeat = true;
    double distance = 100.0;
    /// Goes between the lines of words that scroll sideways, which are all on
    /// one row.
    std::string separator = " \u2022 ";

    [[nodiscard]] bool sideways() const noexcept
    {
        return direction == ScrollDirection::Left || direction == ScrollDirection::Right;
    }
    [[nodiscard]] bool operator==(const Scroll&) const noexcept = default;
};

/// The stored form: only what is not the default.
void to_json(nlohmann::json& j, const Scroll& v);
void from_json(const nlohmann::json& j, Scroll& v);

}  // namespace seventhslide::canvas
