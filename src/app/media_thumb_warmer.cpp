#include "media_thumb_warmer.hpp"

#include "media_thumb_cache.hpp"

#include <seventhslide/freeform/own_media.hpp>

#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace seventhslide::app {

MediaThumbWarmer::MediaThumbWarmer(const OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
{
    // Two cores are left for what is live, where there are more than two, and
    // four large pictures at once are memory enough.
    pool_.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 2, 1, 4));
    // Low, not idle: Qt's own threads take the priority of whichever thread
    // first has them scale a picture, and a live picture may be next.
    pool_.setThreadPriority(QThread::LowPriority);
}

MediaThumbWarmer::~MediaThumbWarmer()
{
    cancel();
    pool_.waitForDone();
}

void MediaThumbWarmer::cancel()
{
    cancelled_->store(true);
    pool_.clear();
    std::erase_if(ending_, [](const auto& batch) { return batch.expired(); });
    ending_.push_back(cancelled_);
    // Jobs queued from now on belong to a new batch.
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    queued_.clear();
    const std::lock_guard lock(video_made_mutex_);
    video_made_.clear();
}

bool MediaThumbWarmer::ending() const
{
    return std::ranges::any_of(ending_, [](const auto& batch) { return !batch.expired(); });
}

void MediaThumbWarmer::warm(db::MediaKind kind, std::vector<std::string> filenames,
                            const std::string& owner)
{
    if (!has_thumbs(kind)) {
        return;
    }
    for (const auto& fn : filenames) {
        queued_.insert(fn);
    }
    if (filenames.empty()) {
        return;
    }
    const auto media_dir = library_.media_root();
    if (media_dir.empty()) {
        return;
    }
    // Queued, not dropped, until cancel: closing a library cancels its batch,
    // so no job starts to write into an outgoing library's media folder.
    // ``this`` outlives every job: the destructor waits for the pool. A
    // Freeform's own files are in its owner's folder; their thumbnails are kept
    // by name with the library's, as their names are unique too.
    const auto dir = owner.empty() ? media_dir / db::media_subdir(kind)
                                   : freeform::own_media_dir(media_dir, owner);
    for (auto& fn : filenames) {
        pool_.start([this, media_dir, dir, kind, own = !owner.empty(), fn = std::move(fn),
                     cancelled = cancelled_] {
            if (cancelled->load()) {
                return;
            }
            const auto source = dir / fn;
            if (kind == db::MediaKind::Image) {
                ensure_media_thumbs_all_tiers(media_dir, source, fn);
                return;
            }
            // A listed video's row is told its thumbs are there, made now
            // or before; a Freeform's own only when they are new.
            const bool had = own && video_thumbs_made(media_dir, fn);
            if (ensure_video_thumbs(media_dir, source, fn) && !had) {
                post_video_thumbs_made(cancelled, fn, own);
            }
        });
    }
}

void MediaThumbWarmer::post_video_thumbs_made(const std::shared_ptr<std::atomic<bool>>& cancelled,
                                              const std::string& filename, bool own)
{
    if (own) {
        // A Freeform's own video: no listing shows it, the editor does.
        QMetaObject::invokeMethod(
            this,
            [this, cancelled] {
                if (!cancelled->load()) {
                    emit ownThumbsMade();
                }
            },
            Qt::QueuedConnection);
        return;
    }
    {
        const std::lock_guard lock(video_made_mutex_);
        if (cancelled->load()) {
            return;
        }
        video_made_.push_back(filename);
        // One pass for however many thumbs land before the GUI thread gets to it.
        if (video_made_.size() > 1) {
            return;
        }
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            std::vector<std::string> made;
            {
                const std::lock_guard lock(video_made_mutex_);
                made.swap(video_made_);
            }
            if (!made.empty()) {  // emptied when its library closed
                emit videoThumbsMade(made);
            }
        },
        Qt::QueuedConnection);
}

}  // namespace seventhslide::app
