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
    follow();
}

void AdvanceTimer::came_in(std::string_view stack_id)
{
    clock_.restart(session_, stack_id, now());
    follow();
}

void AdvanceTimer::follow()
{
    const auto wait = next_step_in();
    if (!wait) {
        wake_->stop();
        return;
    }
    wake_->start(static_cast<int>(
        std::min<session::AdvanceClock::Ms>(*wait, std::numeric_limits<int>::max())));
}

std::optional<session::AdvanceClock::Ms> AdvanceTimer::next_step_in() const
{
    const auto due = clock_.next_due(session_);
    if (!due) {
        return std::nullopt;
    }
    return std::max<session::AdvanceClock::Ms>(*due - now(), 0);
}

void AdvanceTimer::on_due()
try {
    const auto steps = clock_.run(session_, now());
    follow();
    if (!steps.empty()) {
        emit stepped(steps);
    }
} catch (const std::exception& ex) {
    wake_->start(k_again_ms);
    emit errorOccurred(report_entry_error(__func__, ex));
}

} // namespace seventhslide::app
