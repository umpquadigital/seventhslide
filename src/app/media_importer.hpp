#pragma once

// How files come into the media library: copied in by the operator (off the
// GUI thread, FileImporter), taken from a conversion or a download, adopted
// with a Freeform import, or copied into a Freeform document's own folder.
//
// Every library file comes in through ``place_file``: an opaque name of its
// own, moved into place, registered, and filed in its folder while that
// folder exists. What follows - the size note, the thumbnails, the listing -
// is ``announce_placed``'s. MediaController owns one (``importer()``) and
// hands it its own state.

#include "file_importer.hpp"

#include <seventhslide/db/media_kind.hpp>

#include <QString>
#include <QStringList>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

class MediaController;

class MediaImporter {
public:
    explicit MediaImporter(MediaController& media);
    MediaImporter(const MediaImporter&) = delete;
    MediaImporter& operator=(const MediaImporter&) = delete;
    MediaImporter(MediaImporter&&) = delete;
    MediaImporter& operator=(MediaImporter&&) = delete;
    ~MediaImporter() = default;

    /// An import has been started and has not finished.
    [[nodiscard]] bool busy() const noexcept { return files_.busy(); }
    /// 0 to 1 across every import still running.
    [[nodiscard]] double progress() const noexcept { return files_.progress(); }
    /// Stop every import still running: each finishes with its files reported
    /// as stopped (another library is open, or none).
    void cancel_all() { files_.cancel_all(); }

    /// Copy files into ``kind``'s media folder under new opaque names, register
    /// them titled by their source names, and file them in ``folder_id`` when
    /// it is a folder (-1 = none). The copy runs off the GUI thread: this
    /// returns a request id at once, and ``importFinished`` reports that id
    /// exactly once, from the event loop.
    qint64 import_files(db::MediaKind kind, const QStringList& local_paths, qint64 folder_id);

    /// Copy pictures or videos into the folder of a Freeform document's own
    /// files that ``owner`` has (freeform/own_media.hpp), never the
    /// library's: nothing is registered or listed. As ``import_files``, the
    /// copy runs off the GUI thread and ``importFinished`` reports the id
    /// once, its ``filenames`` the files' URLs for the document to name.
    /// Each is called what its source is, or ``title`` when one is given.
    qint64 import_freeform_media(db::MediaKind kind, const QStringList& local_paths,
                                 const std::string& owner, const std::string& title = {});

    /// An import that cannot start: a new request id whose ``importFinished``
    /// reports ``why`` from the event loop.
    qint64 refuse(const QString& why);

    /// What to tell the operator about files just imported (``titles``,
    /// ``bytes`` together); empty for nothing. Sync's: a synced library's
    /// size limit they would go over.
    using ImportNote = std::function<QString(const QStringList& titles, std::int64_t bytes)>;
    /// Asked after each import that placed files; an empty one asks nothing.
    void set_note(ImportNote note) { note_ = std::move(note); }

    /// Take a file made outside the importer - a conversion's output, left
    /// at ``staged`` (a staging name in ``kind``'s media folder) - into the
    /// library under a new opaque name ending in ``extension``, titled
    /// ``title``.
    ///
    /// Without ``replacing`` it is filed in ``folder_id`` (when that folder
    /// still exists). With ``replacing`` (a library file of ``kind``) it takes
    /// that file's place instead: its folder links and every use
    /// (MediaRepository::retarget_file) move to it in the same transaction
    /// that registers it and drops the original's row; the original's bytes
    /// go only once that has committed, and ``filesReplaced`` says so.
    ///
    /// Returns the new filename, or nullopt with ``error`` set. Either way
    /// ``staged`` is gone afterwards.
    std::optional<std::string> adopt_staged(db::MediaKind kind,
                                            const std::filesystem::path& staged,
                                            std::string_view extension,
                                            std::string_view title,
                                            std::optional<std::int64_t> folder_id,
                                            const std::optional<std::string>& replacing,
                                            QString& error);

    /// A file staged in ``kind``'s media folder, for ``adopt_staged_batch``.
    struct StagedMedia {
        db::MediaKind kind = db::MediaKind::Image;
        std::filesystem::path staged;
        std::string extension;
        std::string title;
        std::optional<std::int64_t> folder_id;
    };
    /// ``adopt_staged`` for many files, inside the caller's transaction:
    /// each is moved to a new opaque name and registered (in its folder while
    /// that folder exists). Returns the new names by place. Throws on a
    /// database error or a file that cannot be moved; every file still moved
    /// in is in ``moved`` either way, for the caller to remove if its
    /// transaction does not commit (one a database error refused is gone
    /// already). Nothing is announced until
    /// ``announce_adopted``.
    [[nodiscard]] std::vector<std::string> adopt_staged_batch(const std::vector<StagedMedia>& files,
                                                              std::vector<std::filesystem::path>& moved);
    /// After the caller's transaction committed: the new files' thumbs, the
    /// listings of their kinds, and the size note.
    void announce_adopted(const std::vector<StagedMedia>& files, const std::vector<std::string>& filenames);

private:
    /// A file put in place: where it is, its name and its title.
    struct Placed {
        db::MediaKind kind = db::MediaKind::Image;
        std::filesystem::path path;
        std::string filename;
        std::string title;
    };

    /// Where an import's files go once they are copied.
    struct ImportTarget {
        db::MediaKind kind = db::MediaKind::Image;
        std::optional<std::int64_t> folder_id;
    };

    /// ``staged`` (in ``kind``'s media folder) moved to a new opaque name
    /// ending in ``extension`` and registered titled ``title``, filed in
    /// ``folder_id`` while that folder exists (one deleted meanwhile: loose).
    /// Inside the caller's transaction. Nullopt when the move fails, with
    /// ``staged`` left where it was; a database error throws, the moved file
    /// taken off the disk first.
    [[nodiscard]] std::optional<Placed> place_file(db::MediaKind kind,
                                                   const std::filesystem::path& staged,
                                                   std::string_view extension,
                                                   std::string_view title,
                                                   std::optional<std::int64_t> folder_id);
    /// Once ``placed`` is in: the size note for them all (unless ``note`` is
    /// false), their thumbnails, and each kind's listing read again. A
    /// Freeform's own files (``owner``) are listed nowhere: their thumbnails
    /// are made from its folder.
    void announce_placed(const std::vector<Placed>& placed, const std::string& owner = {},
                         bool note = true);

    /// Move a copied batch into the library and report it. Runs from the
    /// event loop, so it never lets an exception out.
    void finish_import(const ImportTarget& target, ImportBatch batch) noexcept;
    /// ``finish_import`` for ``import_freeform_media``: each file under a
    /// name of its own in the owner's folder, and nothing registered.
    void finish_freeform_import(db::MediaKind kind, const std::string& owner,
                                const std::string& title, ImportBatch batch) noexcept;
    /// Place a batch's copied files, register them and announce them. Fills
    /// ``errors`` and returns the names the files now have.
    [[nodiscard]] QStringList commit_import(const ImportTarget& target,
                                            ImportBatch& batch,
                                            QStringList& errors);
    /// A copied batch for ``dir``: each of ``local_paths``, refused before it
    /// is copied when it is not a file of ``kind``.
    [[nodiscard]] ImportBatch batch_for(db::MediaKind kind, std::filesystem::path dir,
                                        const QStringList& local_paths);

    MediaController& media_;
    qint64 last_id_ = 0;
    ImportNote note_;
    /// Last, so it is destroyed first: its worker is stopped and joined before
    /// anything a finished import would touch goes away. The batches it runs
    /// report to this object.
    FileImporter files_;
};

}  // namespace seventhslide::app
