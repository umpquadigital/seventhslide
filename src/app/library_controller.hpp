#pragma once

// The song and service library.
//
// Owns the repositories over the open database and the list models QML binds
// to: the songs and the list of services. It touches no show. The
// service open in a show is that show's rundown (RundownController). A
// service made here, or an edit of one a show may have open, says so
// (``serviceCreated``, ``serviceChanged``, ``serviceDeleted``), and the
// application passes that on.
//
// The Bibles are BibleLibraryController's (`session.bibles`).
//
// SessionFacade owns one and exposes it as `session.library`.

#include "off_gui.hpp"
#include "rundown_rows.hpp"
#include "service_list_model.hpp"
#include "song_list_model.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/parse/song_import.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QThreadPool>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::app {

class BibleLibraryController;

class LibraryController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    Q_PROPERTY(seventhslide::app::ServiceListModel* services READ services CONSTANT)
    Q_PROPERTY(seventhslide::app::SongListModel* songs READ songs CONSTANT)

public:
    explicit LibraryController(QObject* parent = nullptr);
    ~LibraryController() override;

    /// Point the library at a newly opened database, or let go of one that is
    /// closing. The repositories live exactly as long as the database does.
    void attach(db::Database& db);
    void detach();

    /// The Bibles, which the two calls below pass to. SessionFacade sets
    /// it once both exist; without it they do nothing.
    void set_bibles(BibleLibraryController* bibles) noexcept { bibles_ = bibles; }
    /// BibleLibraryController::set_may_take_shipped, kept here for the sync
    /// code's calls.
    void set_may_take_shipped(std::function<bool()> may_take);
    /// BibleLibraryController::recheck_taking_bibles, kept here for the sync
    /// code's calls.
    void recheck_taking_bibles();
    [[nodiscard]] bool attached() const noexcept { return service_repo_ != nullptr; }

    // --- The list of services ---
    void refresh_services();
    /// Mark service ``service_id`` (none: no service) in the list as the one
    /// open.
    void set_open_service(std::optional<std::int64_t> service_id);
    /// The service open, by the id it has now; none when none is, or it is
    /// gone.
    [[nodiscard]] std::optional<std::int64_t> open_service_now() const;

    /// Re-read every song.
    void refresh_songs();
    /// Re-read only the songs with these uids (sync changed them), and let
    /// go of those no longer here.
    void refresh_songs(const std::set<std::string>& uids);

    /// Create a service dated now, which opens (``serviceCreated``). Its id
    /// once it is made, even if it could not then be opened; -1 when it could
    /// not be made: no library, a blank name, or a failure, which
    /// ``errorOccurred`` reports.
    Q_INVOKABLE qint64 createService(const QString& name);
    /// Create a service dated now, and do not open it. Its id; -1 with no
    /// library or a blank name. Throws when it cannot be written.
    [[nodiscard]] qint64 create_service(const QString& name);

    /// Make a copy of service ``service_id`` called ``name``, dated now, with
    /// everything it holds, and do not open it. Its id; -1 with no library, no
    /// such service or a blank name. Throws when it cannot be written.
    [[nodiscard]] qint64 duplicate_service(qint64 service_id, const QString& name);

    /// Change service ``service_id``: ``change`` holds any of ``name`` (not
    /// blank), ``at`` (when it is held, local ``yyyy-MM-ddTHH:mm:ss``; "" for
    /// no date), ``tags`` (tidied, without repeats), ``audioFades`` (by
    /// output id, each any of fade_in_ms, fade_out_ms and overlap_ms, in ms,
    /// each clamped, and on_play_pause; one left out follows that output's
    /// own), ``themeMap`` (per-output theme overrides, ``{outputId:
    /// {text?, bg?}}``; ``{}`` for none) and ``timers`` (``{kept, removed}``:
    /// its timers' settings in order, as timer_fields.hpp has them, and the
    /// uids of those deleted; TimerRepository::save_service). All of it is
    /// checked first and kept in one step, so a refusal or a failure keeps
    /// none of it. The open service's name, fades and themes take effect at
    /// once. Empty = ok.
    Q_INVOKABLE QString updateService(qint64 service_id, const QVariantMap& change);

    /// Delete a service and its items. Empty = ok.
    Q_INVOKABLE QString deleteService(qint64 service_id);

    /// Service ``service_id``'s details, for Service Settings: ``{uid, name,
    /// date, time, timeLabel, tags, audioFades}`` (``date`` ``yyyy-MM-dd`` and
    /// ``time`` ``HH:mm``, both "" for no date; ``timeLabel`` as the locale
    /// writes it; ``audioFades`` by output id, only the fields each sets).
    /// Empty when it is gone.
    Q_INVOKABLE QVariantMap serviceDetails(qint64 service_id);
    /// The id now of the service of uid ``uid``; 0, which no service has,
    /// when it is gone.
    Q_INVOKABLE qint64 serviceIdFor(const QString& uid);
    /// ``tags`` with ``tag`` added, as a save stores them
    /// (model::normalize_service_tags): tidied, a repeat in any case left
    /// out, no more than a service may have.
    Q_INVOKABLE [[nodiscard]] static QStringList withServiceTag(const QStringList& tags,
                                                                const QString& tag);

    /// How many items service ``service_id`` holds, its dividers aside (the
    /// Services window's line under each name); 0 when it is gone.
    Q_INVOKABLE int serviceItemCount(qint64 service_id);

    /// Per-output service theme overrides (``{outputId: {text?, bg?}}``). Empty map if missing.
    Q_INVOKABLE QVariantMap getServiceThemeMap(qint64 service_id);

    /// Library song fields for the editor; empty map if missing.
    /// Includes authors, songbooks, copyright, ccli, key, transpose, capo,
    /// playSpelling, meter, showCopyright, themeMap, topics and comments, and
    /// the song's uid.
    Q_INVOKABLE QVariantMap getSong(qint64 song_id);
    /// The id now of the song of uid ``uid``; 0, which no song has, when it
    /// is gone.
    Q_INVOKABLE qint64 songIdFor(const QString& uid);

    /// Create library song. Optional ``meta``: authors (list), songbooks
    /// (``[{name, entry, tune}]``), copyright, ccliSongNumber, key, transpose
    /// (semitones from the written chords), capo (a fret), playSpelling
    /// (``""``, ``"sharps"`` or ``"flats"``), meter, showCopyright, themeMap
    /// (``{outputId: {text?, bg?}}``; empty ids omitted), topics (list) and
    /// comments.
    /// Returns {songId} or {error}.
    Q_INVOKABLE QVariantMap createSong(const QString& title,
                                              const QString& lyrics,
                                              const QString& verse_order,
                                              const QVariantMap& meta = {});

    /// Update library song (+ optional meta, same keys as create). Empty = ok.
    /// ``themeMap`` in meta replaces overrides when present; omitted leaves prior map.
    Q_INVOKABLE QString updateSong(qint64 song_id,
                                          const QString& title,
                                          const QString& lyrics,
                                          const QString& verse_order,
                                          const QVariantMap& meta = {});

    /// Delete library songs ``song_ids``, all or none. One already gone is
    /// passed over; with none left to delete, that is the answer. Empty
    /// return = ok.
    Q_INVOKABLE QString deleteSongs(const QVariantList& song_ids);

    // --- Library import ---
    // The files are read off the window's thread: each call returns a
    // request id at once, and its signal tells what it came to.

    /// Import song files of any kind parse::read_song_file reads (OpenLyrics,
    /// OpenSong, ChordPro, SongSelect, plain text). ``songsImported`` tells
    /// {count, ok, errors: ["file: why"], warnings: ["title: what was
    /// dropped"]}.
    Q_INVOKABLE qint64 importSongs(const QStringList& local_paths);

    /// Read song files and hold their songs, saving nothing yet.
    /// ``songFilesRead`` tells a row each for the import window, files that
    /// gave no song first and the rest by title: ``{row, title, format,
    /// note, importable}``; a file that gave none has its name as ``title``
    /// and why as ``note``. Only the latest read is told, and held.
    Q_INVOKABLE qint64 readSongFiles(const QStringList& local_paths);

    /// Save the songs ``readSongFiles`` holds at these ``row``s and let the
    /// rest go. Returns {count, ok, errors: [..]}.
    Q_INVOKABLE QVariantMap importReadSongs(const QVariantList& rows);

    /// Let go of the songs ``readSongFiles`` holds.
    Q_INVOKABLE void discardReadSongs();

    [[nodiscard]] ServiceListModel* services() noexcept { return &services_model_; }
    [[nodiscard]] SongListModel* songs() noexcept { return &songs_model_; }

    /// Song ``song_id``; nullopt without a library or such a song.
    [[nodiscard]] std::optional<model::Song> song(qint64 song_id) const;
    /// Service ``service_id``; nullopt without a library or such a service.
    [[nodiscard]] std::optional<model::Service> service(qint64 service_id) const;
    /// The rows of service ``service_id``, for a rundown to open; null
    /// without a library or such a service.
    [[nodiscard]] std::unique_ptr<IRundownRows> service_rows(qint64 service_id) const;

    /// C++ access for the rest of the application (profile capture reads
    /// songs; exports and imports read and write services).
    [[nodiscard]] db::SongRepository* song_repo() noexcept { return song_repo_.get(); }
    [[nodiscard]] db::ServiceRepository* service_repo() noexcept { return service_repo_.get(); }

signals:
    /// Service ``serviceId`` was created here, to be opened.
    void serviceCreated(qint64 serviceId);
    /// Service ``serviceId``'s name, theme picks or audio fades changed.
    void serviceChanged(qint64 serviceId);
    /// Service ``serviceId``'s date changed, which no show has a copy of.
    void serviceDateChanged(qint64 serviceId);
    /// A service's own timers changed.
    void timersChanged();
    /// Service ``serviceId`` was deleted.
    void serviceDeleted(qint64 serviceId);
    /// An entry point failed and has no return value to carry the reason:
    /// the shell shows ``message`` to the operator (see entry_error.hpp).
    void errorOccurred(const QString& message);
    /// What ``importSongs`` request ``requestId`` came to.
    void songsImported(qint64 requestId, const QVariantMap& result);
    /// What ``readSongFiles`` request ``requestId`` read.
    void songFilesRead(qint64 requestId, const QVariantList& rows);

private:
    /// Song ``song_id`` was saved or deleted here: its row read again, or
    /// let go of, and no other song read.
    void song_changed(std::int64_t song_id);

    /// Save the songs ``files`` gave, read for the library ``generation``
    /// was: ``songsImported``' result.
    QVariantMap save_song_files(OffGui<std::vector<parse::SongFile>> files,
                                std::uint64_t generation);
    /// Hold the songs ``files`` gave: ``songFilesRead``' rows.
    QVariantList hold_song_files(const OffGui<std::vector<parse::SongFile>>& files,
                                 std::uint64_t generation);

    db::Database* db_ = nullptr;
    std::unique_ptr<db::SongRepository> song_repo_;
    /// Songs ``readSongFiles`` read, until they are saved or let go.
    std::vector<model::Song> read_songs_;
    std::unique_ptr<db::ServiceRepository> service_repo_;

    SongListModel songs_model_;
    ServiceListModel services_model_;

    /// The service marked open in the list: the one open in the library
    /// show (``set_open_service``).
    std::optional<std::int64_t> open_service_id_;
    /// Its uid; empty when none is open.
    std::string open_service_uid_;

    /// What the shipped-Bible calls above pass to; not owned.
    BibleLibraryController* bibles_ = nullptr;
    /// Counts each database attached or let go: what a song file read for
    /// one says is not saved to another.
    std::uint64_t generation_ = 0;
    /// The last request id given out (importSongs, readSongFiles).
    qint64 last_request_ = 0;
    /// Song files read: only the latest read is told.
    OffGuiLatest song_reads_;
    /// Reads the song files imported, one job at a time.
    QThreadPool imports_;
};

} // namespace seventhslide::app
