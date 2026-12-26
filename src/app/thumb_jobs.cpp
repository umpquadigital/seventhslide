#include "thumb_jobs.hpp"

#include <QThread>

#include <algorithm>

namespace seventhslide::app {

void set_up_thumb_pool(QThreadPool& pool, int most)
{
    pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 2, 1, most));
    // Low, not idle: Qt's own threads take the priority of whichever thread
    // first has them scale a picture, and a live picture may be next.
    pool.setThreadPriority(QThread::LowPriority);
}

ThumbJobs::ThumbJobs()
{
    set_up_thumb_pool(pool_, 3);
}

void ThumbJobs::library_closed()
{
    std::erase_if(ending_, [](const auto& library) { return library.expired(); });
    ending_.push_back(library_);
    library_ = std::make_shared<const int>(0);
}

bool ThumbJobs::ending() const
{
    return std::ranges::any_of(ending_, [](const auto& library) { return !library.expired(); });
}

}  // namespace seventhslide::app
