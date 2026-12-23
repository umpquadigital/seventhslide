#pragma once

// The timers as a clock on a frame reads them. The show's are
// session::TimerBoard; a frame carries them (SceneFrame::clock_timers), so
// whatever paints it, on any thread, reads the same ones.
//
// Plain C++20 (no Qt).

#include "seventhslide/canvas/clock_timer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::scene {

struct ClockReading {
    std::string text;
    /// It is in overtime.
    bool over = false;
    /// In how long its text changes, in milliseconds; 0 while it stands still.
    std::int64_t changes_in_ms = 0;

    [[nodiscard]] bool operator==(const ClockReading&) const noexcept = default;
};

/// What a clock shows where there are no timers to read: a design, a
/// thumbnail. As wide as a common one, to place it by.
inline constexpr std::string_view k_sample_timer_text = "5:00";

class ClockTimers {
public:
    virtual ~ClockTimers() = default;

    /// What a clock following ``timer`` shows at ``now_ms`` (since the
    /// epoch); none when it shows nothing: there is no such timer, or it is
    /// hidden at its end. Any thread.
    [[nodiscard]] virtual std::optional<ClockReading> read_clock(const canvas::ClockTimer& timer,
                                                                 std::int64_t now_ms) const = 0;

protected:
    ClockTimers() = default;
    ClockTimers(const ClockTimers&) = default;
    ClockTimers& operator=(const ClockTimers&) = default;
};

}  // namespace seventhslide::scene
