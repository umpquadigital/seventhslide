#pragma once

// The threads theme pictures are made on: those a gallery asks for
// (ParallelImageProvider), and, behind them, the jobs that make them ahead of
// being shown (ThemeController::warm_thumbs). One pool, so together they leave
// room for what is live.
//
// PreviewResources owns the one ThumbJobs, so a job outlives the show it was
// for: closing a show never waits for a large picture to decode. A job works
// from copies, and from the preview resources, which wait for it.
//
// Seam: Qt Core (QThreadPool). GUI thread, but for the work itself.

#include "off_gui.hpp"

#include <QObject>
#include <QThreadPool>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace seventhslide::app {

/// Have ``pool`` make thumbnails: ``most`` at once, fewer where that would not
/// leave two cores for what is live, at a low priority where the system has
/// one (Linux does not).
void set_up_thumb_pool(QThreadPool& pool, int most);

class ThumbJobs {
public:
    ThumbJobs();

    [[nodiscard]] QThreadPool& pool() noexcept { return pool_; }
    /// How many jobs one show runs at once: each may decode a large picture.
    [[nodiscard]] int most_at_once() const { return std::min(2, pool_.maxThreadCount()); }
    /// Run ``work`` on the pool, then ``done`` on the GUI thread, unless
    /// ``context`` is gone by then (``run_off_gui``).
    template <typename Work, typename Done>
    void run(QObject* context, Work work, Done done)
    {
        run_off_gui(
            context, pool_, [work = std::move(work), library = library_] { return work(); },
            std::move(done));
    }

    /// The library closed: jobs run for it so far are ending.
    void library_closed();
    /// Whether a job of a library since closed still runs.
    [[nodiscard]] bool ending() const;

private:
    /// Held by each job run while a library is open, so it is gone with the
    /// last of them.
    std::shared_ptr<const int> library_ = std::make_shared<const int>(0);
    std::vector<std::weak_ptr<const int>> ending_;
    /// Last, so it is destroyed first: it waits for the jobs running.
    QThreadPool pool_;
};

}  // namespace seventhslide::app
