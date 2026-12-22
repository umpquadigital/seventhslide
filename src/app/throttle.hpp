#pragma once

// At most one call per interval, and never the last one lost.

#include <QObject>
#include <QTimer>

#include <chrono>
#include <functional>
#include <utility>

namespace seventhslide::app {

/// Calls ``fn`` at most once per ``interval``. A poke after a quiet spell
/// calls it at once; pokes inside the interval fold into one call when it
/// ends, so whatever the last poke announced still goes out. With no interval,
/// each poke calls it. GUI thread.
class Throttle {
public:
    Throttle(std::chrono::milliseconds interval, std::function<void()> fn)
        : fn_(std::move(fn))
    {
        timer_.setSingleShot(true);
        timer_.setInterval(interval);
        QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] {
            if (pending_) {
                pending_ = false;
                fn_();
                timer_.start();
            }
        });
    }
    Throttle(const Throttle&) = delete;
    Throttle& operator=(const Throttle&) = delete;
    Throttle(Throttle&&) = delete;
    Throttle& operator=(Throttle&&) = delete;
    ~Throttle() = default;

    /// Wait ``interval`` between calls from the next one on.
    void set_interval(std::chrono::milliseconds interval) { timer_.setInterval(interval); }

    void poke()
    {
        if (timer_.intervalAsDuration() == std::chrono::milliseconds(0)) {
            timer_.stop();
            pending_ = false;
            fn_();
            return;
        }
        if (timer_.isActive()) {
            pending_ = true;
            return;
        }
        fn_();
        timer_.start();
    }

private:
    std::function<void()> fn_;
    QTimer timer_;
    bool pending_ = false;
};

/// The interval that keeps the operator's previews at about 30 pictures a
/// second when sources draw one every ``period`` for faster destinations: none
/// when they come no oftener than that.
[[nodiscard]] inline std::chrono::milliseconds preview_interval(std::chrono::nanoseconds period)
{
    using std::chrono::milliseconds;
    return period < milliseconds(30) ? milliseconds(33) : milliseconds(0);
}

}  // namespace seventhslide::app
