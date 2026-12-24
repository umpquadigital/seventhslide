#pragma once

// Waiting in a test for something to happen, rather than for a fixed time,
// and the time something took.

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QtGlobal>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <utility>

namespace seventhslide::test {

/// How many times longer a test gives the code under test the times it is
/// held to, where the code runs slower (the sanitizers' build sets it):
/// ``SEVENTHSLIDE_TEST_TIME_SCALE``, 1 unless that is set.
inline int time_scale()
{
    static const int scale = [] {
        bool ok = false;
        const int n = qEnvironmentVariableIntValue("SEVENTHSLIDE_TEST_TIME_SCALE", &ok);
        return ok && n > 0 ? n : 1;
    }();
    return scale;
}

/// ``ms`` made as many times longer (``time_scale``), but never past 250
/// seconds: a test given longer would be stopped by ctest (the sanitizers'
/// preset gives each 300) before it could say what it waited for.
inline int scaled(int ms)
{
    return std::min(ms * time_scale(), 250000);
}

/// Run the event loop until ``done``, or ``ms`` pass: whether it came.
/// Unless given, ``ms`` is 20 seconds, ``scaled``.
template <class Done>
bool wait_until(Done&& done, int ms = scaled(20000))
{
    return QTest::qWaitFor(std::forward<Done>(done), ms);
}

template <class Done>
bool wait_until(Done&& done, std::chrono::milliseconds timeout)
{
    return wait_until(std::forward<Done>(done), static_cast<int>(timeout.count()));
}

/// Run the event loop until ``busy`` has said no for a quarter of a second
/// (a message in flight on loopback takes far less), or ``ms`` pass: whether
/// it settled. It asks ``busy`` between runs of up to 20 ms of events, so a
/// message answered within one run is not seen: links that keep each other
/// alive every 150 ms settle. Unless given, ``ms`` is 20 seconds, ``scaled``.
template <class Busy>
bool settle_while(Busy&& busy, int ms = scaled(20000))
{
    QElapsedTimer timer;
    timer.start();
    QElapsedTimer quiet;
    quiet.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
        if (busy()) {
            quiet.restart();
        } else if (quiet.elapsed() >= 250) {
            return true;
        }
    }
    return false;
}

/// One time for several waits in turn: ``scaled(ms)`` from now. A test that
/// waits more than once gives each wait what is left (``left``), so a stall
/// is said before ctest stops the test.
class Deadline {
public:
    explicit Deadline(int ms) : end_(scaled(ms)) {}
    /// What is left of it, in ms: 0 once it has passed.
    [[nodiscard]] int left() const { return static_cast<int>(std::max<qint64>(0, end_.remainingTime())); }

private:
    QDeadlineTimer end_;
};

/// Milliseconds from ``start`` to now.
inline double ms_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/// Run the event loop for ``ms``, whatever happens or does not: a wait that
/// gives what must not happen the time to, or lets time pass on purpose.
/// It sleeps while nothing is queued, as ``wait_until`` does.
inline void run_events_for(int ms)
{
    QTest::qWait(ms);
}

}  // namespace seventhslide::test
