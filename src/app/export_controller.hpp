#pragma once

// Export: what leaves the library as files to keep or take elsewhere
// (``session.exporter``).
//
// What an export reads from the library's database is read on the GUI thread
// when it is asked for (gui_thread.hpp). The work runs on one worker thread, an
// export at a time in the order asked for, so a long one holds up neither the
// operator nor the outputs. Each reports once, from the event loop, on
// ``exportFinished``.
//
// Every file is written under a temporary name and moved to its place whole. One
// already in an export folder is never replaced: the new one is numbered
// (``util::place_at_free_name``).

#include "media_kind_qml.hpp"

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>

namespace seventhslide::session {
class Session;
}

namespace seventhslide::app {

class BibleLibraryController;
class FreeformLibraryController;
class LibraryController;
class MediaController;
class OpenLibrary;
class PreviewResources;

/// How far an export has got and whether to stop, for the work on the
/// worker thread.
class ExportProgress {
public:
    /// Stopped once ``cancelled`` is true; ``post`` takes what is reported,
    /// on the thread that reports it.
    ExportProgress(std::shared_ptr<std::atomic<bool>> cancelled, std::function<void(double)> post);

    /// The export was cancelled: stop at the next file or slide.
    [[nodiscard]] bool stopped() const { return cancelled_->load(); }
    /// ``fraction`` (0 to 1) of the export is done. Cheap to call often: it
    /// is passed on at most every ``k_interval``, and always at the end.
    void report(double fraction) const;

private:
    static constexpr std::chrono::milliseconds k_interval{100};

    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::function<void(double)> post_;
    mutable std::chrono::steady_clock::time_point last_{};
};

/// What an export did.
struct ExportOutcome {
    /// Exports of images only: things with nothing to draw (a video in a service).
    int skipped = 0;
    /// One for each thing that failed.
    QStringList errors;
    /// What went otherwise than asked without failing it: a picture that was
    /// not on this computer, a row a package could not carry.
    QStringList notes;
};

class ExportController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// An export has been asked for and has not reported.
    Q_PROPERTY(bool exporting READ exporting NOTIFY progressChanged)
    /// 0 to 1 across every export that has not reported.
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    /// Where the export dialogs start (see ``lastFolder()``).
    Q_PROPERTY(QUrl lastFolder READ lastFolder NOTIFY lastFolderChanged)

public:
    ExportController(session::Session& session,
                     PreviewResources& previews,
                     OpenLibrary& open_library,
                     LibraryController& library,
                     BibleLibraryController& bibles,
                     FreeformLibraryController& freeform,
                     MediaController& media,
                     QObject* parent = nullptr);
    /// Stops every export and waits for the worker; the one running stops
    /// at its next slide or file chunk.
    ~ExportController() override;

    // Every export returns a request id at once; ``exportFinished`` reports
    // it once: ``{ok, skipped, errors, notes}`` (ExportOutcome), ``ok`` when
    // nothing failed. ``outputId`` names the output whose slides are
    // exported; empty for every output, each in a folder of the ZIP when there
    // are several. ``file`` and ``folder`` are paths or file:// URLs.

    /// The rows of service ``serviceId`` as images, under ``themeMap`` (as
    /// LibraryController::updateService takes it): Service Settings passes the
    /// map it is editing, saved or not.
    Q_INVOKABLE qint64 exportServiceImages(qint64 serviceId,
                                           const QVariant& themeMap,
                                           const QString& outputId,
                                           const QString& file);
    /// Library songs ``songIds`` as images, in that order.
    Q_INVOKABLE qint64 exportSongImages(const QVariantList& songIds,
                                        const QString& outputId,
                                        const QString& file);
    /// Verses of a chapter, as images: one passage per
    /// ``{verseStart, verseEnd}`` of ``ranges``, as Add makes rows.
    Q_INVOKABLE qint64 exportBibleImages(qint64 bibleId,
                                         const QString& book,
                                         int chapter,
                                         const QVariantList& ranges,
                                         const QString& outputId,
                                         const QString& file);
    /// Freeform items ``itemIds``, then the items in ``folderIds`` and in
    /// their folders, as images.
    Q_INVOKABLE qint64 exportFreeformImages(const QVariantList& itemIds,
                                            const QVariantList& folderIds,
                                            const QString& outputId,
                                            const QString& file);
    /// Library songs ``songIds`` as OpenLyrics files in ``folder``.
    Q_INVOKABLE qint64 exportSongXml(const QVariantList& songIds, const QString& folder);
    /// Library songs ``songIds`` as sheets to print, in that order, under
    /// ``options``: ``chords`` (bool: print the chords over the words),
    /// ``order`` ("listed": each section once, as the verses list has them;
    /// "arranged": as a play order plays them), ``arrangement`` (the
    /// arrangement id "arranged" prints; "" for each song's own play order)
    /// and ``separate`` (bool). One PDF at ``target`` with each song from a
    /// new page; with ``separate``, a PDF per song into the folder ``target``.
    Q_INVOKABLE qint64 exportSongSheets(const QVariantList& songIds,
                                        const QVariantMap& options,
                                        const QString& target);
    /// What Export as sheets can offer for library songs ``songIds``:
    /// ``chords`` (any of them has chords), ``arranged`` (any has a play
    /// order) and ``arrangements`` (``[{id, name, active}]``: a single song's
    /// arrangements, when it has more than one, ``active`` for the one it
    /// plays now, whose order is the song's own; else empty);
    /// ``error`` when the songs could not be read.
    Q_INVOKABLE QVariantMap songSheetChoices(const QVariantList& songIds) const;
    /// Library files ``filenames`` of ``kind``, and folders ``folderIds`` with
    /// everything in them, copied into ``folder``: a file is named by its
    /// title, and a library folder becomes a folder.
    Q_INVOKABLE qint64 exportMediaFiles(seventhslide::app::MediaKindQml::Kind kind,
                                        const QStringList& filenames,
                                        const QVariantList& folderIds,
                                        const QString& folder);

    /// Freeform items ``itemIds``, then the folders ``folderIds`` with all
    /// they hold, kept as folders, as one Freeform file at ``file``.
    Q_INVOKABLE qint64 exportFreeformFile(const QVariantList& itemIds,
                                          const QVariantList& folderIds,
                                          const QString& file);
    /// Service ``serviceId`` as a package at ``file``, under ``themeMap`` as
    /// ``exportServiceImages`` takes it: a ZIP of a Freeform file, which holds
    /// its rundown, songs, Bible passages and Freeform items (songs and Bible
    /// converted as they play from the service), and of its pictures, videos
    /// and audio as files of their own.
    Q_INVOKABLE qint64 exportServicePackage(qint64 serviceId,
                                            const QVariant& themeMap,
                                            const QString& file);

    /// Where the save dialog suggests an export of ``title`` goes: a file named
    /// for it with ``extension`` (".zip", ".pdf", ".ssff", ".ssfb"), in
    /// ``lastFolder``.
    Q_INVOKABLE QUrl suggestedFile(const QString& title,
                                   const QString& extension = QStringLiteral(".zip")) const;
    /// The extension a Freeform file of ``items`` items, and folders or not,
    /// takes: ".ssff" for one item, else ".ssfb".
    Q_INVOKABLE QString freeformFileExtension(int items, bool anyFolder) const;
    /// The folder the last export went to this run, else the Documents
    /// folder: where the export dialogs start.
    [[nodiscard]] QUrl lastFolder() const;

    /// Stop every export: each reports as stopped and leaves no file of its
    /// own behind. The library closing calls this, as what an export reads
    /// (its pictures, its media files) goes with it.
    void cancel_exports();

    [[nodiscard]] bool exporting() const noexcept { return pending_ > 0; }
    [[nodiscard]] double progress() const noexcept;

    /// The work of one export, run on the worker thread.
    using Work = std::function<ExportOutcome(const ExportProgress&)>;

signals:
    void exportFinished(qint64 requestId, const QVariantMap& result);
    void progressChanged();
    void lastFolderChanged();

private:
    using CancelFlag = std::shared_ptr<std::atomic<bool>>;

    /// Queue ``work``, which writes into ``folder``; its outcome is reported
    /// under the id returned.
    qint64 start(const std::filesystem::path& folder, Work work);
    /// An export that cannot start: a new request id whose report says ``why``.
    qint64 refuse(const QString& why);
    /// GUI thread.
    void report(qint64 id, const ExportOutcome& outcome);
    void set_running_fraction(double fraction);

    session::Session& session_;
    PreviewResources& previews_;
    OpenLibrary& open_library_;
    LibraryController& library_;
    BibleLibraryController& bibles_;
    FreeformLibraryController& freeform_;
    MediaController& media_;
    qint64 last_request_id_ = 0;
    std::filesystem::path last_folder_;
    /// Exports asked for and not reported, and those reported since the
    /// last time none were pending, for ``progress``.
    int pending_ = 0;
    int reported_ = 0;
    double running_fraction_ = 0.0;
    /// Shared with the exports asked for since the last cancel.
    CancelFlag cancelled_ = std::make_shared<std::atomic<bool>>(false);
    /// One thread: exports write in order and contend for no disk.
    QThreadPool pool_;
};

}  // namespace seventhslide::app
