#pragma once

// Work that would hold up the window's thread, which also draws the outputs,
// done on a pool and its result told back on the window's thread.
//
// ``run_off_gui`` runs ``work()`` on a pool, then ``done`` with what it came
// to, on ``context``'s thread; not at all once ``context`` is gone, so
// ``done`` may use whatever ``context`` goes with. What ``work`` throws
// reaches ``done`` as the result's ``error``.
//
// ``SEVENTHSLIDE_EXPECT_OFF_GUI`` marks work that never runs on the window's
// thread. Run there, it calls the handler ``set_off_gui_violation_handler``
// set (the tests fail), or warns once.
//
// Built on the link's ``run_off_thread``, adding what the work throws.

#include "entry_error.hpp"

#include <seventhslide/link/off_thread.hpp>

#include <QCoreApplication>
#include <QObject>
#include <QThread>
#include <QThreadPool>

#include <atomic>
#include <exception>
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

template <typename Work, typename Done>
void run_off_gui(QObject* context, QThreadPool& pool, Work work, Done done)
{
    using Result = std::invoke_result_t<Work&>;
    static_assert(!std::is_void_v<Result>, "work() returns what done is told");
    link::run_off_thread(
        context, pool,
        [work = std::move(work)]() mutable {
            OffGui<Result> told;
            try {
                told.value.emplace(work());
            } catch (...) {
                told.error = std::current_exception();
            }
            return told;
        },
        [done = std::move(done)](OffGui<Result> told) mutable {
            // An exception must not leave Qt's event dispatch.
            try {
                done(std::move(told));
            } catch (const std::exception& ex) {
                (void)report_entry_error("run_off_gui", ex);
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
