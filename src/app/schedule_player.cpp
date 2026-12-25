// A show playing a signage program's schedule (see the header).

#include "schedule_player.hpp"

#include "advance_timer.hpp"
#include "entry_error.hpp"
#include "live_sources.hpp"
#include "playback_controller.hpp"
#include "show_engine.hpp"
#include "signage_time.hpp"
#include "web_sources.hpp"

#include <QDateTime>
#include <QTimer>

#include <algorithm>
#include <exception>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app {
namespace {

/// The longest it goes without looking at the clock while it plays: the
/// wall clock may be set, or the computer wake from sleep.
constexpr qint64 k_look_ms = 60'000;

}  // namespace

SchedulePlayer::SchedulePlayer(ShowEngine& engine, QObject* parent)
    : QObject(parent), engine_(engine), runner_(engine.session(), engine.advance()), wake_(new QTimer(this))
{
    wake_->setSingleShot(true);
    wake_->setTimerType(Qt::PreciseTimer);
    connect(wake_, &QTimer::timeout, this, &SchedulePlayer::run);
    connect(&engine.advance(), &AdvanceTimer::stepped, this, &SchedulePlayer::stepped);
    const auto changed = &SchedulePlayer::playing_changed;
    connect(&engine.playback(), &PlaybackController::programMediaEnded, this, changed);
    connect(&engine.web_sources(), &WebSources::stateChanged, this, changed);
    connect(&engine.live_sources(), &LiveSources::stateChanged, this, changed);
}

void SchedulePlayer::set_schedule(const model::SignageProgram& program,
                                  const QTimeZone& zone,
                                  const std::vector<model::SignageEntry>& entries,
                                  std::set<std::int64_t> ready)
{
    std::vector<signage::EntryTiming> timings;
    timings.reserve(entries.size());
    for (const auto& e : entries) {
        timings.push_back({e.id, instant_in(zone, e.starts_at), instant_in(zone, e.ends_at), e.speed_ms});
    }
    std::set<std::string, std::less<>> looping;
    for (const auto& stack : engine_.session().stack_defs()) {
        if (model::stack_loops(program, stack.id)) {
            looping.insert(stack.id);
        }
    }
    runner_.set_schedule(std::move(timings), std::move(looping));
    ready_ = std::move(ready);
    if (playing_) {
        run();
    }
}

void SchedulePlayer::set_ready(std::set<std::int64_t> ready)
{
    if (ready == ready_) {
        return;
    }
    ready_ = std::move(ready);
    if (playing_) {
        run_soon();
    }
}

void SchedulePlayer::start()
{
    if (playing_) {
        return;
    }
    playing_ = true;
    run();
}

void SchedulePlayer::stop()
{
    if (!playing_) {
        return;
    }
    playing_ = false;
    wake_->stop();
    runner_.stop();
    emit liveChanged();
    emit ran();
}

void SchedulePlayer::stepped(const std::vector<session::StackAdvance>& steps)
{
    // A step is noted at once, and the plan carried out once it is done.
    if (playing_) {
        runner_.stepped(steps);
        run_soon();
    }
}

void SchedulePlayer::playing_changed()
{
    if (playing_) {
        run_soon();
    }
}

void SchedulePlayer::run_soon()
{
    if (std::exchange(run_queued_, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            run_queued_ = false;
            run();
        },
        Qt::QueuedConnection);
}

void SchedulePlayer::run()
try {
    if (!playing_) {
        return;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    signage::Runner::Probe probe;
    probe.ready = ready_;
    probe.in_trouble = [this](std::string_view stack_id) {
        return engine_.program_in_trouble(stack_id);
    };
    const auto out = runner_.run(now, probe);
    if (out.changed) {
        emit liveChanged();
    }
    auto delay = k_look_ms;
    if (out.wake) {
        delay = std::clamp<qint64>(*out.wake - now, 0, k_look_ms);
    }
    wake_->start(static_cast<int>(delay));
    emit ran();
} catch (const std::exception& ex) {
    wake_->start(static_cast<int>(k_look_ms));
    emit errorOccurred(report_entry_error(__func__, ex));
}

}  // namespace seventhslide::app
