#pragma once

// A timer as the operator makes it: what it counts. How far it has got is not
// here but in the show (session/timer_board.hpp), and what is shown once its
// time is up is each clock's to say (canvas/clock_timer.hpp).
//
// A library's timers can be used anywhere in it. A service's own are for that
// service alone, and go when it does.
//
// Plain C++20 (no Qt).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::model {

enum class TimerKind : std::uint8_t {
    /// Down from a length.
    Countdown,
    /// Down to a time of day, with nothing to start.
    CountdownTo,
    /// Up from nothing, to a limit when it has one.
    Elapsed,
};

[[nodiscard]] std::string_view to_string(TimerKind kind) noexcept;
[[nodiscard]] TimerKind timer_kind_from_string(std::string_view name) noexcept;

inline constexpr int k_timer_default_length_s = 5 * 60;
/// The longest a timer counts to: 99:59:59.
inline constexpr int k_timer_max_length_s = 100 * 3600 - 1;
inline constexpr int k_seconds_a_day = 24 * 3600;

/// Names the timer every library has, which counts down to the start of the
/// service that is open. It is never stored; no stored timer's uid (hex) is
/// the same.
inline constexpr std::string_view k_service_start_timer = "service_start";

struct Timer {
    std::optional<std::int64_t> id;
    /// What names it on every computer. A slide or theme that shows it says
    /// its name instead (canvas/clock_timer.hpp).
    std::string uid;
    /// The service it belongs to; none for one of the library's.
    std::optional<std::int64_t> service_id;
    std::string name;
    TimerKind kind = TimerKind::Countdown;
    // Each kind keeps what only it uses, so one changed to another kind and
    // back is as it was.
    /// What a Countdown counts down from.
    int length_s = k_timer_default_length_s;
    /// What an Elapsed timer counts up to; 0 for no limit.
    int limit_s = 0;
    /// The time a CountdownTo counts to, in seconds from midnight.
    int time_of_day_s = 0;
    std::int64_t sort_order = 0;

    [[nodiscard]] bool operator==(const Timer&) const = default;
};

/// ``timer`` with its name trimmed and its times in range.
[[nodiscard]] Timer normalized(Timer timer);

} // namespace seventhslide::model
