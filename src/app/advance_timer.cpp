#include "advance_timer.hpp"

#include "entry_error.hpp"

#include <seventhslide/session/session.hpp>

#include <QTimer>

#include <algorithm>
#include <exception>
#include <limits>

namespace seventhslide::app {
namespace {

/// How long a step that failed waits to be taken again.
constexpr int k_again_ms = 1000;

}  // namespace

AdvanceTimer::AdvanceTimer(session::Session& session, QObject* parent)
    : QObject(parent)
    , session_(session)
    , wake_(new QTimer(this))
{
    steady_.start();
    wake_->setSingleShot(true);
    // A one-second slide lands on its deadline, not up to a coarse timer's
    // slack after it.
    wake_->setTimerType(Qt::PreciseTimer);
    connect(wake_, &QTimer::timeout, this, &AdvanceTimer::on_due);
}

session::AdvanceClock::Ms AdvanceTimer::now() const
{
    return steady_.elapsed();
}

void AdvanceTimer::settings_set(std::string_view stack_id)
{
    clock_.reset(session_, stack_id, now());
    arm();
}

void AdvanceTimer::came_in(std::string_view stack_id)
{
    clock_.restart(session_, stack_id, now());
    arm();
}

void AdvanceTimer::follow()
{
    arm();
}

std::optional<session::AdvanceClock::Ms> AdvanceTimer::next_step_in() const
{
    const auto due = clock_.next_due(session_);
    if (!due) {
        return std::nullopt;
    }
    return std::max<session::AdvanceClock::Ms>(*due - now(), 0);
}

void AdvanceTimer::arm()
{
    const auto due = clock_.next_due(session_);
    if (!due) {
        wake_->stop();
        return;
    }
    const auto wait = std::clamp<session::AdvanceClock::Ms>(*due - now(), 0,
                                                             std::numeric_limits<int>::max());
    wake_->start(static_cast<int>(wait));
}

void AdvanceTimer::on_due()
try {
    const auto steps = clock_.run(session_, now());
    arm();
    if (!steps.empty()) {
        emit stepped(steps);
    }
} catch (const std::exception& ex) {
    wake_->start(k_again_ms);
    emit errorOccurred(report_entry_error(__func__, ex));
}

} // namespace seventhslide::app
