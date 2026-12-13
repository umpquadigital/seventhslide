#include "media_thumb_warmer.hpp"

#include "media_thumb_cache.hpp"

#include <seventhslide/freeform/own_media.hpp>

#include <QMetaObject>

#include <filesystem>

namespace seventhslide::app {

MediaThumbWarmer::MediaThumbWarmer(const OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
{
    // One warmer at a time: the work is mostly disk, and a pool sized to the
    // CPU only competes with the UI for it.
    pool_.setMaxThreadCount(1);
}

MediaThumbWarmer::~MediaThumbWarmer()
{
    cancel();
    pool_.waitForDone();
}

void MediaThumbWarmer::cancel()
{
    pool_.clear();
    cancelled_->store(true);
    // Jobs queued from now on belong to a new batch.
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    queued_.clear();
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
    // so a job never writes into an outgoing library's media folder past the
    // file it is on. ``this`` outlives every job: the destructor waits for
    // the pool. A Freeform's own files are in its owner's folder; their
    // thumbnails are kept by name with the library's, as their names are
    // unique too.
    const auto dir = owner.empty() ? media_dir / db::media_subdir(kind)
                                   : freeform::own_media_dir(media_dir, owner);
    pool_.start([this, media_dir, dir, kind, own = !owner.empty(),
                 filenames = std::move(filenames), cancelled = cancelled_] {
        for (const auto& fn : filenames) {
            if (cancelled->load()) {
                return;
            }
            const auto source = dir / fn;
            if (kind == db::MediaKind::Image) {
                ensure_media_thumbs_all_tiers(media_dir, source, fn);
                continue;
            }
            // A listed video's row is told its thumbs are there, made now
            // or before; a Freeform's own only when they are new.
            const bool had = own && video_thumbs_made(media_dir, fn);
            if (ensure_video_thumbs(media_dir, source, fn) && !had) {
                post_video_thumbs_made(cancelled, fn, own);
            }
        }
    });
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
        video_made_.emplace_back(cancelled, filename);
    }
    // One pass for however many thumbs land before the GUI thread gets to it.
    if (video_posted_.exchange(true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            video_posted_.store(false);
            std::vector<std::pair<std::shared_ptr<std::atomic<bool>>, std::string>> made;
            {
                const std::lock_guard lock(video_made_mutex_);
                made.swap(video_made_);
            }
            std::vector<std::string> names;
            names.reserve(made.size());
            for (auto& [batch_cancelled, name] : made) {
                if (!batch_cancelled->load()) {  // else of a library since closed
                    names.push_back(std::move(name));
                }
            }
            if (!names.empty()) {
                emit videoThumbsMade(names);
            }
        },
        Qt::QueuedConnection);
}

}  // namespace seventhslide::app
