#pragma once

// Makes media files' thumbnails ahead of being shown, off the GUI thread: an
// image's tiers, a video's frame. MediaController owns one and queues what a
// listing shows and what an import brings; what is made is told back on the
// GUI thread.
//
// Each file is a job of its own, a few at a time, at a low priority where the
// system has one (Linux does not). A library that closes cancels its jobs
// (``cancel``): those running finish their file, so nothing writes into an
// outgoing library's media folder past them.

#include "open_library.hpp"

#include <seventhslide/db/media_kind.hpp>

#include <QObject>
#include <QThreadPool>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace seventhslide::app {

/// Whether ``kind``'s files have thumbnails: an image's own picture, a
/// video's frame. Sound shows its glyph.
[[nodiscard]] constexpr bool has_thumbs(db::MediaKind kind) noexcept
{
    return kind == db::MediaKind::Image || kind == db::MediaKind::Video;
}

class MediaThumbWarmer final : public QObject {
    Q_OBJECT

public:
    explicit MediaThumbWarmer(const OpenLibrary& library, QObject* parent = nullptr);
    /// Cancels, then waits for the jobs running, so teardown never waits on a
    /// backlog.
    ~MediaThumbWarmer() override;

    /// Whether ``filename`` is new to this library's warming: true the first
    /// time it is asked, when its caller warms it. A listing rebuilt (every
    /// search keystroke, every folder change) warms only those.
    [[nodiscard]] bool queue_first(const std::string& filename)
    {
        return queued_.insert(filename).second;
    }
    /// Make the thumbnails of ``filenames`` of ``kind``, or of the files of a
    /// Freeform's ``owner`` (freeform/own_media.hpp), in the background. Each
    /// counts as queued from now on. Sound, or no library, makes nothing.
    void warm(db::MediaKind kind, std::vector<std::string> filenames, const std::string& owner = {});
    /// ``filename`` is queued afresh when it is next asked for: it arrived,
    /// and a warm that found it missing made nothing.
    void forget(const std::string& filename) { queued_.erase(filename); }
    /// Nothing is queued: another library is open. Jobs already queued run.
    void forget_all() { queued_.clear(); }
    /// Drop queued jobs, and forget what was queued. Those running finish
    /// their file, and tell nothing. Call before the media folder they write
    /// into goes away.
    void cancel();
    /// Whether a job canceled as it ran is still at its file, or what it had
    /// to tell is still on its way to the GUI thread.
    [[nodiscard]] bool ending() const;

signals:
    /// Listed videos whose thumbnails are on disk, made now or before, once
    /// for however many land before the GUI thread gets to them. A batch
    /// cancelled meanwhile is left out.
    void videoThumbsMade(const std::vector<std::string>& filenames);
    /// A Freeform's own video's thumbnails were made (no listing shows it).
    void ownThumbsMade();

private:
    /// From a job: video ``filename``'s thumbs are there.
    void post_video_thumbs_made(const std::shared_ptr<std::atomic<bool>>& cancelled,
                                const std::string& filename, bool own);

    const OpenLibrary& library_;
    /// Each job holds the cancel flag of the batch it was queued in by
    /// shared_ptr, so the flag outlives this object for as long as any job can
    /// read it.
    QThreadPool pool_;
    std::shared_ptr<std::atomic<bool>> cancelled_ = std::make_shared<std::atomic<bool>>(false);
    /// The flags of canceled batches: one lives as long as a job of its batch.
    std::vector<std::weak_ptr<std::atomic<bool>>> ending_;
    /// Images and videos this library has already queued.
    std::unordered_set<std::string> queued_;
    /// Videos whose thumbs a job has seen made since the last pass over them.
    /// One is posted while there are any. A cancelled batch adds none.
    std::mutex video_made_mutex_;
    std::vector<std::string> video_made_;
};

}  // namespace seventhslide::app
