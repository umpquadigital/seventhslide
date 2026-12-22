#include <seventhslide/render/frame_rate.hpp>

#include <seventhslide/util/frame_ratio.hpp>

#include <QTimer>

#include <algorithm>
#include <cmath>

namespace seventhslide::render {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::nanoseconds;

}  // namespace

bool is_frame_rate(double rate) noexcept
{
    // Not a number is neither.
    return rate >= k_min_frame_rate && rate <= k_max_frame_rate;
}

double kept_frame_rate(double rate) noexcept
{
    return std::round(rate * 1000.0) / 1000.0;
}

nanoseconds frame_period(double rate) noexcept
{
    Q_ASSERT(rate > 0.0);
    // From its fastest double up to 120, whose period is rounded.
    double fast = util::frame_ratio(rate).rate();
    int halved = 0;
    while (fast <= k_max_frame_rate / 2) {
        fast *= 2;
        ++halved;
    }
    return nanoseconds(std::llround(1e9 / fast)) * (1LL << halved);
}

nanoseconds source_period_for(nanoseconds fastest) noexcept
{
    // A Blackmagic mode of 29.97 counts as 30.
    constexpr nanoseconds k_slowest{34'000'000};
    while (fastest > k_slowest) {
        fastest /= 2;
    }
    return fastest;
}

Clock::time_point next_beat(Clock::time_point now, nanoseconds period) noexcept
{
    Q_ASSERT(period.count() > 0);
    return now - now.time_since_epoch() % period + period;
}

Clock::time_point next_tick_due(Clock::time_point due, nanoseconds period,
                                Clock::time_point now) noexcept
{
    const auto next = due + period;
    return next > now ? next : next_beat(now, period);
}

BeatTimer::BeatTimer(QObject* parent)
    : QObject(parent)
    , timer_(new QTimer(this))
{
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        due_ = next_tick_due(due_, period_, Clock::now());
        arm();
        emit tick();
    });
}

void BeatTimer::set_period(nanoseconds period)
{
    Q_ASSERT(period.count() > 0);
    if (period == period_) {
        return;
    }
    period_ = period;
    if (timer_->isActive()) {
        due_ = next_beat(Clock::now(), period_);
        arm();
    }
}

void BeatTimer::start()
{
    if (timer_->isActive()) {
        return;
    }
    due_ = next_beat(Clock::now(), period_);
    arm();
}

void BeatTimer::stop()
{
    timer_->stop();
}

bool BeatTimer::is_active() const
{
    return timer_->isActive();
}

void BeatTimer::arm()
{
    const auto left = due_ - Clock::now();
    timer_->start(std::max(std::chrono::milliseconds(0),
                           std::chrono::ceil<std::chrono::milliseconds>(left)));
}

}  // namespace seventhslide::render
