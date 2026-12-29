#pragma once

// The timers of the open library as they run: what each reads now, and the
// operator's start, pause and reset. A timer past its time counts on into
// overtime until it is paused or reset: what a clock shows then is the clock's
// to say (canvas::ClockEnd).
//
// It reads no clock: its owner passes the time, so a test runs hours at once.
// The time is the computer's own (wall) clock, unlike AdvanceClock's, as a run
// outlives the process: one kept by the clock is right again after a restart
// or a sleep, when no steady clock has counted on. The owner says when that
// clock was set (``clock_moved``).
//
// Every timer of the library is on the board, whichever service is open, so a
// service opened by mistake and closed again does not lose the other's runs.
//
// A timer to a time of day counts to that time on the clock, across daylight
// saving too.

#include "seventhslide/library/timer_run_store.hpp"
#include "seventhslide/model/timer.hpp"
#include "seventhslide/scene/clock_timers.hpp"

#include <QDateTime>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::session {

enum class TimerState : std::uint8_t {
    /// Not started.
    Idle,
    Running,
    Paused,
};

struct TimerReading {
    TimerState state = TimerState::Idle;
    /// What it has counted. 0 for one that counts to a time.
    std::int64_t elapsed_ms = 0;
    /// What it counts in all. None for one that counts to a time, or counts up
    /// with no limit.
    std::optional<std::int64_t> length_ms;
    /// What is left, below 0 in overtime. None for one that counts up with no
    /// limit.
    std::optional<std::int64_t> left_ms;

    [[nodiscard]] bool operator==(const TimerReading&) const noexcept = default;
};

/// How long after its time a CountdownTo is in overtime before it counts to
/// the next day's.
inline constexpr std::int64_t k_time_passed_ms = std::int64_t{4} * 3600 * 1000;
/// A run is forgotten, and its timer reads as not started, this long after it
/// was last worked or, for one left running, reached its length, whichever
/// is later: it is another day's. The same with the application open or
/// closed meanwhile.
inline constexpr std::int64_t k_run_kept_ms = std::int64_t{24} * 3600 * 1000;

/// A clock that goes on into overtime once the service has started shows
/// nothing after this long: a service of another day is open.
inline constexpr std::int64_t k_service_overtime_ms = std::int64_t{24} * 3600 * 1000;

/// The whole seconds ``timer``, reading ``reading``, shows, below 0 in
/// overtime. Those left are rounded up, so one stands at its length as it
/// starts and at zero as it ends.
[[nodiscard]] std::int64_t shown_seconds(const model::Timer& timer, const TimerReading& reading);
/// What a clock shows of ``timer``, reading ``reading``: its ``shown_seconds``.
[[nodiscard]] scene::ClockReading clock_reading(const model::Timer& timer, const TimerReading& reading);

class TimerBoard final : public scene::ClockTimers {
public:
    /// The library's timers at ``now``, every service's included. A run goes
    /// on under its timer's new settings, and goes with a timer that went, or
    /// that counts another way now. Whether ``runs`` changed.
    bool set_timers(std::vector<model::Timer> timers, const QDateTime& now);
    [[nodiscard]] const std::vector<model::Timer>& timers() const noexcept { return timers_; }
    /// Service ``id`` is open (nullopt: none), and starts at ``start``, in
    /// local time; none with no date on it. ``start`` is what
    /// ``model::k_service_start_timer`` counts to.
    void set_open_service(std::optional<std::int64_t> id, std::optional<QDateTime> start)
    {
        open_service_ = id;
        service_start_ = std::move(start);
    }
    [[nodiscard]] std::optional<std::int64_t> open_service() const noexcept { return open_service_; }
    [[nodiscard]] const std::optional<QDateTime>& service_start() const noexcept { return service_start_; }

    /// What timer ``uid`` reads at ``now``; none for a timer that is not
    /// there, or the service's start with no service to start.
    [[nodiscard]] std::optional<TimerReading> read(std::string_view uid,
                                                   const QDateTime& now) const;

    /// The timer a clock finds by ``name``: the open service's own, or the
    /// library's when not ``service``. Case and the spaces round it aside; the
    /// first in its list of two called the same.
    [[nodiscard]] const model::Timer* find_named(bool service, std::string_view name) const;
    [[nodiscard]] std::optional<scene::ClockReading> read_clock(const canvas::ClockTimer& clock,
                                                                std::int64_t now_ms) const override;

    /// Whether an action of the open service (model::TimerAction) can work
    /// timer ``uid``: the library's own or that service's, and not one that
    /// counts to a time.
    [[nodiscard]] bool takes_actions(std::string_view uid) const;

    // Each is false when it changes nothing: no such timer, one that counts to
    // a time (which nobody works), or one already so.

    /// Start timer ``uid``, or go on from where it was paused.
    bool start(std::string_view uid, const QDateTime& now) { return set_running(uid, now, true); }
    bool pause(std::string_view uid, const QDateTime& now) { return set_running(uid, now, false); }
    /// Back to not started.
    bool reset(std::string_view uid);

    /// What to keep for ``restore``.
    [[nodiscard]] const library::TimerRuns& runs() const noexcept { return runs_; }
    /// Take up ``runs`` as kept, after ``set_timers``, but for those too old
    /// (``k_run_kept_ms``).
    void restore(const library::TimerRuns& runs, const QDateTime& now);
    /// The computer's clock, which read ``was`` (milliseconds since the
    /// epoch), was set ``by_ms`` later, or earlier when negative. The runs
    /// move with it, so none jumps; but one worked later than ``was`` is by
    /// the right clock already. Whether ``runs`` changed.
    bool clock_moved(std::int64_t was, std::int64_t by_ms);

private:
    [[nodiscard]] const model::Timer* find(std::string_view uid) const;
    /// ``find``, for a timer the operator works.
    [[nodiscard]] const model::Timer* worked(std::string_view uid) const;
    /// ``timer``'s run; one not started when it has none, or one too old.
    [[nodiscard]] library::TimerRun run_of(const model::Timer& timer, const QDateTime& now) const;
    bool set_running(std::string_view uid, const QDateTime& now, bool running);
    /// Keep ``run`` for ``timer``, as it is now; none for one not started.
    void keep(const model::Timer& timer, library::TimerRun run);
    /// ``runs`` as the timers here take them up at ``now``.
    [[nodiscard]] library::TimerRuns taken_up(const library::TimerRuns& runs, const QDateTime& now) const;

    std::vector<model::Timer> timers_;
    library::TimerRuns runs_;
    std::optional<std::int64_t> open_service_;
    std::optional<QDateTime> service_start_;
};

} // namespace seventhslide::session
