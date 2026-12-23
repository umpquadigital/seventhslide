#pragma once

// What a clock that shows a timer follows, and what it does once time runs out.
//
// It names the timer and does not hold its uid. A service's timers are its
// own, so a theme that says the service's "Sermon" finds each service's; and
// a uid in a theme or a slide makes it need that record (db::names_in), so
// one deleted would hold up every later change to the theme on other
// computers.
//
// Plain C++20 (no Qt).

#include "seventhslide/model/timer.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace seventhslide::canvas {

enum class ClockFollows : std::uint8_t {
    /// The start of the service that is open.
    ServiceStart,
    /// The open service's own timer called ``ClockTimer::name``.
    Service,
    /// The library's timer called that.
    Library,
};

/// What a clock does once its timer has counted all it had to. The timer
/// itself counts on, so two clocks on one can each do their own.
enum class ClockEnd : std::uint8_t {
    /// Stays there.
    Stop,
    /// Goes on into overtime.
    KeepCounting,
    /// Shows nothing.
    Hide,
};

[[nodiscard]] std::string_view to_string(ClockFollows follows) noexcept;
[[nodiscard]] ClockFollows clock_follows_from_string(std::string_view name) noexcept;
[[nodiscard]] std::string_view to_string(ClockEnd end) noexcept;
[[nodiscard]] ClockEnd clock_end_from_string(std::string_view name) noexcept;

inline constexpr std::string_view k_clock_over_color = "#ff3b30";

struct ClockTimer {
    ClockFollows follows = ClockFollows::ServiceStart;
    /// The timer's name; none for the service's start.
    std::string name;
    ClockEnd at_end = ClockEnd::Stop;
    /// Its text's color in overtime.
    std::string over_color{k_clock_over_color};

    [[nodiscard]] bool operator==(const ClockTimer&) const noexcept = default;
};

/// The stored form: only what is not the default.
void to_json(nlohmann::json& j, const ClockTimer& v);
void from_json(const nlohmann::json& j, ClockTimer& v);

}  // namespace seventhslide::canvas
