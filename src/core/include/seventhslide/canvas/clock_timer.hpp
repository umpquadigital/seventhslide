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

#include "seventhslide/canvas/enum_names.hpp"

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

inline constexpr util::Named<ClockFollows> k_clock_follows[] = {
    {ClockFollows::ServiceStart, "service_start"},
    {ClockFollows::Service, "service"},
    {ClockFollows::Library, "library"},
};
[[nodiscard]] constexpr const auto& enum_names(ClockFollows) noexcept { return k_clock_follows; }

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

inline constexpr util::Named<ClockEnd> k_clock_ends[] = {
    {ClockEnd::Stop, "stop"},
    {ClockEnd::KeepCounting, "keep_counting"},
    {ClockEnd::Hide, "hide"},
};
[[nodiscard]] constexpr const auto& enum_names(ClockEnd) noexcept { return k_clock_ends; }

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
