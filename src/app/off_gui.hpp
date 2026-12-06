#pragma once

// Work that would hold up the window's thread, which also draws the outputs,
// done on a pool and its result told back on the window's thread.
//
// ``run_off_gui`` runs ``work()`` on a pool, then ``done`` with what it came
// to, on ``context``'s thread; not at all once ``context`` is gone, so
// ``done`` may use whatever ``context`` goes with. What ``work`` throws
// reaches ``done`` as the result's ``error``. Given an ``OffGuiLatest`` (one
// of ``context``'s own), a call that a later one, or ``drop``, has passed is
// not told at all.
//
// ``SEVENTHSLIDE_EXPECT_OFF_GUI`` marks work that never runs on the window's
// thread. Run there, it calls the handler ``set_off_gui_violation_handler``
// set (the tests fail), or warns once.
//
// Seam: Qt Core (QThreadPool, QPromise, QFutureWatcher).

#include "entry_error.hpp"

#include <QCoreApplication>
#include <QFutureWatcher>
#include <QObject>
#include <QPromise>
#include <QThread>
#include <QThreadPool>

#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace seventhslide::app {

/// What ``work`` came to: its value, or what it threw.
template <typename T>
struct OffGui {
    std::optional<T> value;
    std::exception_ptr error;

    /// What the operator is told of ``error`` (logged as ``entry``); empty
    /// when there is none.
    [[nodiscard]] QString error_text(const char* entry) const
    {
        if (!error) {
            return {};
        }
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& ex) {
            return report_entry_error(entry, ex);
        } catch (...) {
            qWarning("SeventhSlide: %s failed", entry);
            return QObject::tr("Something went wrong.");
        }
    }
};

/// Requests of one kind, counted on the window's thread: only the latest is
/// told what it came to.
class OffGuiLatest {
public:
    [[nodiscard]] std::uint64_t next() noexcept { return ++serial_; }
    [[nodiscard]] bool is_latest(std::uint64_t serial) const noexcept { return serial == serial_; }
    /// No request made so far is told what it came to.
    void drop() noexcept { ++serial_; }

private:
    std::uint64_t serial_ = 0;
};

template <typename Work, typename Done>
void run_off_gui(QObject* context, QThreadPool& pool, Work work, Done done)
{
    using Result = std::invoke_result_t<Work&>;
    static_assert(!std::is_void_v<Result>, "work() returns what done is told");
    using Told = OffGui<Result>;
    auto promise = std::make_shared<QPromise<Told>>();
    // The watcher is the context's: gone with it, so is ``done``.
    auto* watcher = new QFutureWatcher<Told>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context,
                     [watcher, done = std::move(done)]() mutable {
                         watcher->deleteLater();
                         auto future = watcher->future();
                         if (future.resultCount() == 0) {
                             return;
                         }
                         // An exception must not leave Qt's event dispatch.
                         try {
                             done(future.takeResult());
                         } catch (const std::exception& ex) {
                             (void)report_entry_error("run_off_gui", ex);
                         }
                     });
    watcher->setFuture(promise->future());
    promise->start();
    pool.start([promise, work = std::move(work)]() mutable {
        Told told;
        try {
            told.value.emplace(work());
        } catch (...) {
            told.error = std::current_exception();
        }
        promise->addResult(std::move(told));
        promise->finish();
    });
}

/// As above; ``done`` is left out once a later request of ``latest``'s
/// kind, or its ``drop``, has passed this one.
template <typename Work, typename Done>
void run_off_gui(QObject* context, QThreadPool& pool, OffGuiLatest& latest, Work work, Done done)
{
    const auto serial = latest.next();
    run_off_gui(context, pool, std::move(work),
                [&latest, serial, done = std::move(done)](auto told) mutable {
                    if (latest.is_latest(serial)) {
                        done(std::move(told));
                    }
                });
}

/// Called with what ran on the window's thread although marked not to.
using OffGuiViolation = void (*)(const char* what);

namespace detail {
inline std::atomic<OffGuiViolation> g_off_gui_violation{nullptr};
}  // namespace detail

/// What a marked function run on the window's thread does: ``handler``, or,
/// when null, warn once for each place.
inline void set_off_gui_violation_handler(OffGuiViolation handler)
{
    detail::g_off_gui_violation.store(handler);
}

/// ``what`` is running: if on the window's thread, the handler, or a
/// warning unless ``warned`` already was.
inline void expect_off_gui(const char* what, std::atomic<bool>& warned)
{
    const auto* app = QCoreApplication::instance();
    if (app == nullptr || QThread::currentThread() != app->thread()) {
        return;
    }
    if (const auto handler = detail::g_off_gui_violation.load()) {
        handler(what);
    } else if (!warned.exchange(true)) {
        qWarning("SeventhSlide: %s runs on the window's thread", what);
    }
}

}  // namespace seventhslide::app

/// This must never run on the window's thread (see off_gui.hpp).
#define SEVENTHSLIDE_EXPECT_OFF_GUI(what)                                  \
    do {                                                                   \
        static std::atomic<bool> seventhslide_off_gui_warned_{false};      \
        ::seventhslide::app::expect_off_gui((what), seventhslide_off_gui_warned_); \
    } while (false)
