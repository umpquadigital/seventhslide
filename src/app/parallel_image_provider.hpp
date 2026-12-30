#pragma once

// A FunctionImageProvider whose pictures are drawn several at once.
//
// Qt draws every other provider's pictures one after another, on the one
// thread its pixmap reader has: a gallery of them fills in card by card, and
// waits for whatever else was asked for before it. This one draws on a pool.
// Its pictures always load asynchronously, whatever the Image says.
//
// The function runs on several threads at once, and what it reads must not go
// while it does. Qt deletes a provider only after its last response, which on
// an engine's way out may be never, so ``stop_with`` the engine: nothing is
// drawn, and no response told, once that is gone. The engine ends the thread
// its responses are on, and a post to a thread as it ends may wake a dispatcher
// already deleted.

#include "function_image_provider.hpp"

#include <QQuickAsyncImageProvider>
#include <QThreadPool>

#include <memory>

namespace seventhslide::app {

class ParallelImageProvider final : public QQuickAsyncImageProvider {
public:
    /// Draws on ``pool``, ahead of what waits there at its usual priority (0).
    /// ``pool`` lasts for as long as pictures are asked for.
    ParallelImageProvider(QThreadPool& pool, FunctionImageProvider::Draw draw,
                          FunctionImageProvider::Placeholder placeholder);
    /// Stops, as ``stop_with`` does.
    ~ParallelImageProvider() override;

    /// As ``engine`` is destroyed, wait for the pictures being drawn to be told
    /// of, and draw and tell no more. One that waits on the GUI thread has to
    /// have been let go by then (``g_gui_calls_closed``).
    void stop_with(const QObject& engine);

    /// A request canceled before its turn (its card is gone) draws nothing.
    [[nodiscard]] QQuickImageResponse* requestImageResponse(const QString& id,
                                                            const QSize& requested) override;

private:
    class Drawer;

    QThreadPool& pool_;
    /// Shared with the pictures waiting, which may outlive this.
    const std::shared_ptr<Drawer> drawer_;
};

}  // namespace seventhslide::app
