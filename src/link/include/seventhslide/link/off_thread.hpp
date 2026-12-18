#pragma once

// Work the link does off its thread: a file read through, a change file
// checked at the gate. ``run_off_thread`` runs ``work()`` on a pool, then
// ``done`` with what it returned, back on ``context``'s thread; not at all
// once ``context`` is gone, so ``done`` may use whatever ``context`` goes
// with.
//
// Work that can fail says so in what it returns. What it throws all the same
// is caught on the pool and said in the log, and ``done`` is not told: the
// process goes on, and whatever waited on ``done`` waits on. No result stands
// in for one never made, as any would say something happened that did not.
//
// Seam: Qt Core (QThreadPool, QPromise, QFutureWatcher, logging).

#include <QFutureWatcher>
#include <QObject>
#include <QPromise>
#include <QThreadPool>
#include <QtGlobal>

#include <exception>
#include <memory>
#include <type_traits>
#include <utility>

namespace seventhslide::link {

template <typename Work, typename Done>
void run_off_thread(QObject* context, QThreadPool& pool, Work work, Done done)
{
    using Result = std::invoke_result_t<Work&>;
    auto promise = std::make_shared<QPromise<Result>>();
    // The watcher is the context's: gone with it, so is ``done``.
    auto* watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context,
                     [watcher, done = std::move(done)]() mutable {
                         watcher->deleteLater();
                         auto future = watcher->future();
                         if (future.resultCount() > 0) {
                             done(future.takeResult());
                         }
                     });
    watcher->setFuture(promise->future());
    promise->start();
    pool.start([promise, work = std::move(work)]() mutable {
        try {
            promise->addResult(work());
        } catch (const std::exception& ex) {
            qWarning("SeventhSlide: work off the window's thread failed: %s", ex.what());
        } catch (...) {
            qWarning("SeventhSlide: work off the window's thread failed");
        }
        promise->finish();
    });
}

}  // namespace seventhslide::link
