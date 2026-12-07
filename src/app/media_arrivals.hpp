#pragma once

// What sync knows of the open library's files that are not here yet, by path
// under the media folder ("images/<name>"), and whether sync is paused while
// something is live. MediaController holds it, tells QML of it and passes on
// what SyncController says; a file that comes is let go.

#include <QObject>
#include <QVariantMap>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace seventhslide::app {

/// What sync knows of a file of the open library that is not here yet.
struct FileArrival {
    enum class State {
        /// Its bytes are coming: ``bytes`` of ``size`` so far.
        Downloading,
        /// Asked for, or to be, of a computer connected.
        Queued,
        /// No computer that shares the library is connected.
        Waiting,
        /// Every computer connected said it has not got it.
        Nowhere,
        /// Not here, and a computer connected is itself getting it (``via``).
        Elsewhere,
    };
    State state = State::Queued;
    std::int64_t bytes = 0;
    std::int64_t size = 0;
    /// ``Elsewhere``: the name of the computer it is on its way to.
    std::string via = {};
    bool operator==(const FileArrival&) const = default;
};

class MediaArrivals final : public QObject {
    Q_OBJECT

public:
    explicit MediaArrivals(QObject* parent = nullptr);

    /// What sync knows, in place of what it knew.
    void set(std::map<std::string, FileArrival> arrivals);
    /// What is on its way is held while something is live.
    void set_paused(bool paused);
    /// The files at ``paths`` are here: sync's word on them is let go.
    void arrived(const std::vector<std::string>& paths);

    [[nodiscard]] bool paused() const noexcept { return paused_; }
    /// Moves whenever what ``at`` says of any file changes.
    [[nodiscard]] int revision() const noexcept { return revision_; }
    /// Whether sync knows of no file not here.
    [[nodiscard]] bool empty() const noexcept { return arrivals_.empty(); }
    /// Whether sync says the file at ``path`` is not here but coming: from a
    /// computer connected, or one that is not yet. Not one every computer
    /// connected said it has not got.
    [[nodiscard]] bool on_its_way(const std::string& path) const;
    /// ``{state, progress, text}`` for the file at ``path`` (see
    /// ``MediaController::arrival``); empty when sync knows nothing of it.
    [[nodiscard]] QVariantMap at(const std::string& path) const;

signals:
    /// What ``at`` says of a file, or ``paused``, changed (``revision`` moved).
    void changed();

private:
    std::map<std::string, FileArrival> arrivals_;
    bool paused_ = false;
    int revision_ = 0;
};

} // namespace seventhslide::app
