#include "seventhslide/session/timer_board.hpp"

#include "seventhslide/db/timer_names.hpp"
#include "seventhslide/scene/chrome_text.hpp"

#include <QString>
#include <QTime>

#include <algorithm>
#include <string>
#include <utility>

namespace seventhslide::session {
namespace {

using library::TimerRun;
using model::Timer;
using model::TimerKind;

/// What ``timer`` counts in all; none when it has no limit.
[[nodiscard]] std::optional<std::int64_t> length_of(const Timer& timer)
{
    const std::int64_t seconds = timer.kind == TimerKind::Elapsed ? timer.limit_s : timer.length_s;
    return seconds > 0 ? std::optional(seconds * 1000) : std::nullopt;
}

/// ``run`` brought up to ``now``: what it has counted by then.
[[nodiscard]] TimerRun at(TimerRun run, const QDateTime& now)
{
    const std::int64_t now_ms = now.toMSecsSinceEpoch();
    if (run.running) {
        // A clock put back counts nothing until it is past where it was.
        run.elapsed_ms += std::max(std::int64_t{0}, now_ms - run.at_ms);
    }
    run.at_ms = now_ms;
    return run;
}

/// ``run`` is another day's (``k_run_kept_ms``). One worked later than now is
/// not: a computer just started may not have set its clock yet.
[[nodiscard]] bool too_old(const Timer& timer, const TimerRun& run, const QDateTime& now)
{
    auto last = run.at_ms;
    if (const auto length = run.running ? length_of(timer) : std::nullopt) {
        last += std::max(std::int64_t{0}, *length - run.elapsed_ms);
    }
    return now.toMSecsSinceEpoch() - last > k_run_kept_ms;
}

[[nodiscard]] TimerReading reading_to(const QDateTime& target, const QDateTime& now)
{
    return {.state = TimerState::Running, .left_ms = now.msecsTo(target)};
}

/// What a clock that does ``at_end`` shows of ``timer``, reading ``reading``;
/// none once it hides.
[[nodiscard]] std::optional<scene::ClockReading> shown_by(canvas::ClockEnd at_end, const Timer& timer, TimerReading reading)
{
    const bool ended = reading.state != TimerState::Idle && reading.left_ms && *reading.left_ms <= 0;
    if (ended && at_end == canvas::ClockEnd::Hide) {
        return std::nullopt;
    }
    if (ended && at_end == canvas::ClockEnd::Stop) {
        reading.state = TimerState::Paused;
        reading.elapsed_ms += std::exchange(*reading.left_ms, 0);
    }
    return clock_reading(timer, reading);
}

/// The time ``timer`` counts to at ``now``: yesterday's or today's until
/// ``k_time_passed_ms`` after it, then the next.
[[nodiscard]] QDateTime target_of(const Timer& timer, const QDateTime& now)
{
    const auto local = now.toLocalTime();
    const auto time = QTime(0, 0).addSecs(timer.time_of_day_s);
    for (const int day : {-1, 0}) {
        const QDateTime target(local.date().addDays(day), time);
        if (target.msecsTo(now) <= k_time_passed_ms) {
            return target;
        }
    }
    return {local.date().addDays(1), time};
}

} // namespace

scene::ClockReading clock_reading(const Timer& timer, const TimerReading& reading)
{
    scene::ClockReading out;
    // With the first second past its end, not while it still reads its end.
    out.over = reading.left_ms && *reading.left_ms <= -1000;
    std::int64_t seconds = 0;
    std::int64_t changes_in = 0;
    if (timer.kind == TimerKind::Elapsed || !reading.left_ms) {
        seconds = reading.elapsed_ms / 1000;
        changes_in = 1000 - reading.elapsed_ms % 1000;
    } else {
        const auto left = *reading.left_ms;
        // Division drops the part of a second: that rounds what is below zero
        // up already.
        seconds = left / 1000 + (left % 1000 > 0 ? 1 : 0);
        changes_in = left - (seconds - 1) * 1000;
    }
    out.text = scene::format_timer(seconds);
    out.changes_in_ms = reading.state == TimerState::Running ? changes_in : 0;
    return out;
}

const Timer* TimerBoard::find(std::string_view uid) const
{
    const auto it = std::ranges::find(timers_, uid, &Timer::uid);
    return it != timers_.end() ? &*it : nullptr;
}

const Timer* TimerBoard::worked(std::string_view uid) const
{
    const auto* timer = find(uid);
    return timer != nullptr && timer->kind != TimerKind::CountdownTo ? timer : nullptr;
}

TimerRun TimerBoard::run_of(const Timer& timer, const QDateTime& now) const
{
    const auto it = runs_.find(timer.uid);
    return it != runs_.end() && !too_old(timer, it->second, now) ? it->second : TimerRun{};
}

void TimerBoard::keep(const Timer& timer, TimerRun run)
{
    if (!run.running && run.elapsed_ms == 0) {
        runs_.erase(timer.uid);
        return;
    }
    run.counts_up = timer.kind == TimerKind::Elapsed;
    runs_.insert_or_assign(timer.uid, run);
}

library::TimerRuns TimerBoard::taken_up(const library::TimerRuns& runs, const QDateTime& now) const
{
    library::TimerRuns out;
    for (const auto& [uid, run] : runs) {
        const auto* timer = worked(uid);
        // What was counted down says nothing of a count up.
        if (timer == nullptr || run.counts_up != (timer->kind == TimerKind::Elapsed)) {
            continue;
        }
        if (!too_old(*timer, run, now)) {
            out.emplace(uid, run);
        }
    }
    return out;
}

bool TimerBoard::set_timers(std::vector<Timer> timers, const QDateTime& now)
{
    timers_ = std::move(timers);
    const auto was = std::exchange(runs_, taken_up(runs_, now));
    return runs_ != was;
}

std::optional<TimerReading> TimerBoard::read(std::string_view uid, const QDateTime& now) const
{
    if (uid == model::k_service_start_timer) {
        return service_start_ ? std::optional(reading_to(*service_start_, now)) : std::nullopt;
    }
    const auto* timer = find(uid);
    if (timer == nullptr) {
        return std::nullopt;
    }
    if (timer->kind == TimerKind::CountdownTo) {
        return reading_to(target_of(*timer, now), now);
    }
    const auto run = at(run_of(*timer, now), now);
    TimerReading out;
    out.state = run.running          ? TimerState::Running
                : run.elapsed_ms > 0 ? TimerState::Paused
                                     : TimerState::Idle;
    out.elapsed_ms = run.elapsed_ms;
    out.length_ms = length_of(*timer);
    if (out.length_ms) {
        out.left_ms = *out.length_ms - run.elapsed_ms;
    }
    return out;
}

const Timer* TimerBoard::find_named(bool service, std::string_view name) const
{
    const auto key = db::timer_name_key(name);
    if (key.isEmpty() || (service && !open_service_)) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(timers_, [&](const Timer& timer) {
        return timer.service_id == (service ? open_service_ : std::nullopt) && db::timer_name_key(timer.name) == key;
    });
    return it != timers_.end() ? &*it : nullptr;
}

std::optional<scene::ClockReading> TimerBoard::read_clock(const canvas::ClockTimer& clock,
                                                          std::int64_t now_ms) const
{
    const auto now = QDateTime::fromMSecsSinceEpoch(now_ms);
    if (clock.follows == canvas::ClockFollows::ServiceStart) {
        if (!service_start_) {
            return std::nullopt;
        }
        if (clock.at_end == canvas::ClockEnd::KeepCounting
            && now.msecsTo(*service_start_) < -k_service_overtime_ms) {
            return std::nullopt;
        }
        return shown_by(clock.at_end, Timer{.kind = TimerKind::CountdownTo}, reading_to(*service_start_, now));
    }
    const auto* timer = find_named(clock.follows == canvas::ClockFollows::Service, clock.name);
    const auto reading = timer != nullptr ? read(timer->uid, now) : std::nullopt;
    return reading ? shown_by(clock.at_end, *timer, *reading) : std::nullopt;
}

bool TimerBoard::start(std::string_view uid, const QDateTime& now)
{
    const auto* timer = worked(uid);
    const auto reading = read(uid, now);
    if (timer == nullptr || !reading || reading->state == TimerState::Running) {
        return false;
    }
    auto run = at(run_of(*timer, now), now);
    run.running = true;
    keep(*timer, run);
    return true;
}

bool TimerBoard::pause(std::string_view uid, const QDateTime& now)
{
    const auto* timer = worked(uid);
    const auto reading = read(uid, now);
    if (timer == nullptr || !reading || reading->state != TimerState::Running) {
        return false;
    }
    auto run = at(run_of(*timer, now), now);
    run.running = false;
    keep(*timer, run);
    return true;
}

bool TimerBoard::reset(std::string_view uid)
{
    const auto it = runs_.find(uid);
    if (it == runs_.end()) {
        return false;
    }
    runs_.erase(it);
    return true;
}

void TimerBoard::restore(const library::TimerRuns& runs, const QDateTime& now)
{
    runs_ = taken_up(runs, now);
}

bool TimerBoard::clock_moved(std::int64_t was, std::int64_t by_ms)
{
    bool moved = false;
    for (auto& [uid, run] : runs_) {
        if (run.at_ms <= was) {
            run.at_ms = std::max(std::int64_t{0}, run.at_ms + by_ms);
            moved = true;
        }
    }
    return moved;
}

} // namespace seventhslide::session
