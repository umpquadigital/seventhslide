#pragma once

// Files a program sends to the library through the API, a part at a time
// (docs/API.md, "Sending files").
//
// A part is appended off the GUI thread to a staging file beside where the
// whole will go, and the last one hands that file to MediaImporter, as a
// download does. Uploads belong to the open library: closing it drops them.

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/remote/remote_bridge.hpp>

#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace seventhslide::app {

class SessionFacade;

class MediaUploads final : public QObject {
    Q_OBJECT

public:
    /// How long an upload is kept with no part sent.
    static constexpr std::chrono::minutes k_idle{30};

    using Answer = std::function<void(remote::CommandResult)>;

    explicit MediaUploads(SessionFacade& facade);
    ~MediaUploads() override;

    /// Command::UploadStart: a file of ``bytes`` bytes called ``name``, for
    /// ``folder`` or the top level.
    [[nodiscard]] remote::CommandResult start(db::MediaKind kind, const std::string& name, double bytes,
                                              std::optional<std::int64_t> folder);
    /// Command::UploadCancel.
    [[nodiscard]] remote::CommandResult cancel(const std::string& id);
    /// IRemoteBridge::receive_upload.
    void receive(const std::string& id, std::uint64_t offset, std::string part, const Answer& answer);

    /// Drop the uploads sent no part for ``idle``.
    void drop_idle(std::chrono::steady_clock::duration idle = k_idle);

private:
    struct Upload {
        db::MediaKind kind = db::MediaKind::Image;
        std::string title;
        std::optional<std::int64_t> folder;
        std::uint64_t bytes = 0;
        std::uint64_t received = 0;
        std::filesystem::path staged;
        /// Its name in the library, once it is there.
        std::string filename;
        bool writing = false;
        std::chrono::steady_clock::time_point used;
    };
    using Uploads = std::map<std::string, Upload>;

    enum class Written { Yes, No, NotAPicture };

    /// Whether the disk holds the whole of ``upload`` and the rest of the others
    /// that are coming.
    [[nodiscard]] bool has_room(const Upload& upload) const;
    /// Append ``part`` to ``staged``, which holds ``offset`` bytes; with
    /// ``picture``, the file is then whole and must be one. Off the GUI
    /// thread.
    [[nodiscard]] static Written write_part(const std::filesystem::path& staged, std::uint64_t offset,
                                            const std::string& part, bool picture);
    /// ``size`` more bytes of upload ``id`` were written, or not: its answer.
    [[nodiscard]] remote::CommandResult on_written(const std::string& id, std::size_t size, Written written);
    /// Forget an upload, and remove what was sent of it.
    Uploads::iterator drop(Uploads::iterator upload);
    void drop_all();

    SessionFacade& facade_;
    Uploads uploads_;
    QTimer idle_timer_;
    /// One thread, so a file is removed after the write that was under way.
    /// Last, so it is waited for while the rest is still there.
    QThreadPool pool_;
};

}  // namespace seventhslide::app
