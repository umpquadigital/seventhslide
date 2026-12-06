#pragma once

// The song, Bible and service library.
//
// Owns the repositories over the open database and the list models QML binds
// to: the songs, the Bibles and the list of services. It touches no show. The
// service open in a show is that show's rundown (RundownController). A
// service made here, or an edit of one a show may have open, says so
// (``serviceCreated``, ``serviceChanged``, ``serviceDeleted``), and the
// application passes that on.
//
// SessionFacade owns one and exposes it as `session.library`.

#include "library_models.hpp"
#include "off_gui.hpp"
#include "rundown_rows.hpp"
#include "service_list_model.hpp"
#include "shipped_bibles.hpp"
#include "song_list_model.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/parse/bible.hpp>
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
#include <utility>
#include <vector>

namespace seventhslide::app {

class LibraryController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    Q_PROPERTY(seventhslide::app::ServiceListModel* services READ services CONSTANT)
    Q_PROPERTY(seventhslide::app::SongListModel* songs READ songs CONSTANT)
    /// Every imported Bible, for Settings.
    Q_PROPERTY(seventhslide::app::BibleListModel* bibles READ bibles CONSTANT)
    /// The Bibles switched on: the ones offered where a translation is picked.
    Q_PROPERTY(seventhslide::app::BibleListModel* enabledBibles READ enabledBibles CONSTANT)
    Q_PROPERTY(seventhslide::app::BibleVerseListModel* bibleVerses READ bibleVerses CONSTANT)
    Q_PROPERTY(qint64 selectedBibleId READ selectedBibleId NOTIFY bibleBrowseChanged)
    Q_PROPERTY(QString selectedBibleName READ selectedBibleName NOTIFY bibleBrowseChanged)
    /// The selected Bible's abbreviation; empty when it has none.
    Q_PROPERTY(QString selectedBibleAbbreviation READ selectedBibleAbbreviation
                   NOTIFY bibleBrowseChanged)
    Q_PROPERTY(QString selectedBibleBook READ selectedBibleBook NOTIFY bibleBrowseChanged)
    Q_PROPERTY(int selectedBibleChapter READ selectedBibleChapter NOTIFY bibleBrowseChanged)
    /// The Library panel's tab showing (its id: ``songs``, ``browser``, ...).
    /// Kept per computer, like the Audio Mixer's: it is how this operator
    /// works at this screen, not part of the library.
    Q_PROPERTY(QString shownTab READ shownTab WRITE setShownTab NOTIFY shownTabChanged)
    /// The Library panel's tabs as Settings arranged them (their ids), kept
    /// per computer for the same reason. See LibraryTabs.js for what is made
    /// of ids that are missing or no longer exist.
    Q_PROPERTY(QStringList tabOrder READ tabOrder WRITE setTabOrder NOTIFY tabLayoutChanged)
    Q_PROPERTY(QStringList hiddenTabs READ hiddenTabs WRITE setHiddenTabs NOTIFY tabLayoutChanged)
    /// The most tabs its strip shows at once; a narrow panel shows fewer.
    Q_PROPERTY(int tabsShown READ tabsShown WRITE setTabsShown NOTIFY tabLayoutChanged)

public:
    explicit LibraryController(QObject* parent = nullptr);
    ~LibraryController() override;

    /// Point the library at a newly opened database, or let go of one that is
    /// closing. The repositories live exactly as long as the database does.
    /// Once an open has settled, the library takes its copy of the shipped
    /// Bibles if it has not had it.
    void attach(db::Database& db);
    void detach();

    /// Whether the library takes writes here (a viewer's does not).
    void set_may_write(std::function<bool()> may_write) { may_write_ = std::move(may_write); }
    /// Whether the library may take its copy of the shipped Bibles here: only
    /// where it was made, as FontController's shipped fonts. Yes when unset.
    void set_may_take_shipped(std::function<bool()> may_take) { may_take_shipped_ = std::move(may_take); }
    /// Where the shipped Bibles are (``k_shipped_bibles_dir`` unless set).
    void set_shipped_bibles_dir(QString dir) { shipped_bibles_dir_ = std::move(dir); }
    /// Copy the shipped Bibles into the library, the first time only, so one
    /// removed stays removed. One the library has a Bible of that name for
    /// keeps its own. They are read and written off this thread, through a
    /// connection of the worker's own (take_shipped_bibles_into), so a
    /// library held only in memory takes none. The lists gain each as it
    /// lands. Nothing if a copy is already under way.
    void take_shipped_bibles();
    /// Whether the library may still take the shipped Bibles here (it may be
    /// written, and was made here), and Bibles imported (it may be written):
    /// if not, stop those writes under way.
    void recheck_taking_bibles();
    /// Stop the copy of the shipped Bibles and the Bible imports under way:
    /// nothing more is written, and the workers have let go of the library's
    /// file when this returns. Before the library closes, or the app quits,
    /// so their own writes do not wait on them.
    void stop_taking_bibles();
    /// A copy of the shipped Bibles, or a Bible import, has the library
    /// open, to write or wait to.
    [[nodiscard]] bool taking_bibles() const;
    [[nodiscard]] bool attached() const noexcept { return service_repo_ != nullptr; }

    // --- The list of services ---
    void refresh_services();
    /// Mark service ``service_id`` (none: no service) in the list as the one
    /// open.
    void set_open_service(std::optional<std::int64_t> service_id);

    /// Re-read every song.
    void refresh_songs();
    /// Re-read only the songs with these uids (sync changed them), and let
    /// go of those no longer here.
    void refresh_songs(const std::set<std::string>& uids);
    /// Re-read the Bible lists and keep the browse selection on a Bible that
    /// is switched on.
    void refresh_bibles();

    /// Create a service dated now, which opens (``serviceCreated``). Its id
    /// once it is made, even if it could not then be opened; -1 when it could
    /// not be made: no library, a blank name, or a failure, which
    /// ``errorOccurred`` reports.
    Q_INVOKABLE qint64 createService(const QString& name);

    /// Change service ``service_id``: ``change`` holds any of ``name`` (not
    /// blank), ``at`` (when it is held, local ``yyyy-MM-ddTHH:mm:ss``; "" for
    /// no date), ``tags`` (tidied, without repeats), ``audioFades`` (by
    /// output id, each any of fade_in_ms, fade_out_ms and overlap_ms, in ms,
    /// each clamped, and on_play_pause; one left out follows that output's
    /// own) and ``themeMap`` (per-output theme overrides, ``{outputId:
    /// {text?, bg?}}``; ``{}`` for none). All of it is checked first and kept
    /// in one step, so a refusal or a failure keeps none of it. The open
    /// service's name, fades and themes take effect at once. Empty = ok.
    Q_INVOKABLE QString updateService(qint64 service_id, const QVariantMap& change);

    /// Delete a service and its items. Empty = ok.
    Q_INVOKABLE QString deleteService(qint64 service_id);

    /// Service ``service_id``'s details, for Service Settings: ``{name, date,
    /// time, timeLabel, tags, audioFades}`` (``date`` ``yyyy-MM-dd`` and
    /// ``time`` ``HH:mm``, both "" for no date; ``timeLabel`` as the locale
    /// writes it; ``audioFades`` by output id, only the fields each sets).
    /// Empty when it is gone.
    Q_INVOKABLE QVariantMap serviceDetails(qint64 service_id);

    /// How many items service ``service_id`` holds, its dividers aside (the
    /// Services window's line under each name); 0 when it is gone.
    Q_INVOKABLE int serviceItemCount(qint64 service_id);

    /// Per-output service theme overrides (``{outputId: {text?, bg?}}``). Empty map if missing.
    Q_INVOKABLE QVariantMap getServiceThemeMap(qint64 service_id);

    /// Library song fields for the editor; empty map if missing.
    /// Includes authors, songbooks, copyright, ccli, key, transpose, capo,
    /// playSpelling, meter, showCopyright, themeMap, topics and comments.
    Q_INVOKABLE QVariantMap getSong(qint64 song_id);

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

    /// Delete library song (deleteSongs). Empty return = ok.
    QString delete_song(qint64 song_id);
    /// Delete library songs ``song_ids``, all or none. One already gone is
    /// passed over; with none left to delete, that is the answer. Empty
    /// return = ok.
    Q_INVOKABLE QString deleteSongs(const QVariantList& song_ids);

    Q_INVOKABLE bool selectBible(qint64 bible_id);

    /// Resolve free-text ref (``John 3:16``) against the selected bible. On
    /// success: updates browse selection + verse
    /// list and returns {success, book, chapter, verse_start, verse_end, ref, ...}.
    /// Empty / invalid refs clear the verse list and say why in "message". A
    /// library that cannot be read answers {success: false} and says so by
    /// ``errorOccurred``.
    Q_INVOKABLE QVariantMap resolveBibleRef(const QString& reference);

    /// Prefix/alias book suggestions for the selected bible (max 12).
    Q_INVOKABLE QStringList suggestBibleBooks(const QString& prefix);

    /// Rename a bible translation. Empty return = ok.
    Q_INVOKABLE QString renameBible(qint64 bible_id, const QString& name);

    /// Set a translation's short name. Empty return = ok.
    Q_INVOKABLE QString setBibleAbbreviation(qint64 bible_id, const QString& abbreviation);
    /// Switch a translation on or off. Empty return = ok.
    Q_INVOKABLE QString setBibleEnabled(qint64 bible_id, bool enabled);

    /// Delete a bible (+ verses). Empty return = ok.
    Q_INVOKABLE QString deleteBible(qint64 bible_id);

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

    /// Import one Zefania/OSIS/OpenSong bible XML, read and written off the
    /// window's thread (a library held only in memory is written here).
    /// ``bibleImported`` tells {id, name, verseCount} or {error}.
    Q_INVOKABLE qint64 importBible(const QString& local_path);

    [[nodiscard]] ServiceListModel* services() noexcept { return &services_model_; }
    [[nodiscard]] SongListModel* songs() noexcept { return &songs_model_; }
    [[nodiscard]] BibleListModel* bibles() noexcept { return &bible_model_; }
    [[nodiscard]] BibleListModel* enabledBibles() noexcept { return &enabled_bible_model_; }
    [[nodiscard]] BibleVerseListModel* bibleVerses() noexcept { return &bible_verses_model_; }

    [[nodiscard]] qint64 selectedBibleId() const noexcept
    {
        return selected_bible_id_.value_or(-1);
    }
    [[nodiscard]] QString selectedBibleName() const { return selected_bible_name_; }
    [[nodiscard]] QString selectedBibleAbbreviation() const
    {
        return selected_bible_abbreviation_;
    }
    [[nodiscard]] QString selectedBibleBook() const { return selected_bible_book_; }
    [[nodiscard]] int selectedBibleChapter() const noexcept { return selected_bible_chapter_; }
    [[nodiscard]] QString shownTab() const { return shown_tab_; }
    void setShownTab(const QString& tab);
    [[nodiscard]] QStringList tabOrder() const { return tab_order_; }
    void setTabOrder(const QStringList& order);
    [[nodiscard]] QStringList hiddenTabs() const { return hidden_tabs_; }
    void setHiddenTabs(const QStringList& hidden);
    [[nodiscard]] int tabsShown() const noexcept { return tabs_shown_; }
    void setTabsShown(int count);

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
    [[nodiscard]] db::BibleRepository* bible_repo() noexcept { return bible_repo_.get(); }
    /// Verses ``verse_start``..``verse_end`` of ``book_name`` ``chapter`` in
    /// Bible ``bible_id``; nullopt without a library or such a passage.
    [[nodiscard]] std::optional<model::BiblePassage> bible_passage(qint64 bible_id,
                                                                 const QString& book_name,
                                                                 int chapter,
                                                                 int verse_start,
                                                                 int verse_end) const;

signals:
    /// Service ``serviceId`` was created here, to be opened.
    void serviceCreated(qint64 serviceId);
    /// Service ``serviceId``'s name, theme picks or audio fades changed.
    void serviceChanged(qint64 serviceId);
    /// Service ``serviceId`` was deleted.
    void serviceDeleted(qint64 serviceId);
    /// The Bible browse selection moved.
    void bibleBrowseChanged();
    void shownTabChanged();
    void tabLayoutChanged();
    /// An entry point failed and has no return value to carry the reason:
    /// the shell shows ``message`` to the operator (see entry_error.hpp).
    void errorOccurred(const QString& message);
    /// What ``importSongs`` request ``requestId`` came to.
    void songsImported(qint64 requestId, const QVariantMap& result);
    /// What ``readSongFiles`` request ``requestId`` read.
    void songFilesRead(qint64 requestId, const QVariantList& rows);
    /// What ``importBible`` request ``requestId`` came to.
    void bibleImported(qint64 requestId, const QVariantMap& result);

private:
    /// Song ``song_id`` was saved or deleted here: its row read again, or
    /// let go of, and no other song read.
    void song_changed(std::int64_t song_id);

    [[nodiscard]] bool may_write() const { return !may_write_ || may_write_(); }
    [[nodiscard]] bool may_take_shipped() const { return !may_take_shipped_ || may_take_shipped_(); }
    /// A shipped Bible is in the library ``generation`` was, or all are.
    void took_shipped_bible(std::uint64_t generation);
    /// Save the songs ``files`` gave, read for the library ``generation``
    /// was: ``songsImported``' result.
    QVariantMap save_song_files(OffGui<std::vector<parse::SongFile>> files,
                                std::uint64_t generation);
    /// Hold the songs ``files`` gave: ``songFilesRead``' rows.
    QVariantList hold_song_files(const OffGui<std::vector<parse::SongFile>>& files,
                                 std::uint64_t generation);
    /// ``bible`` read for the library ``generation`` was, written here (a
    /// library held only in memory): ``bibleImported``' result.
    QVariantMap insert_bible(const OffGui<parse::ParsedBible>& bible, std::uint64_t generation);
    /// Tell ``bibleImported`` for request ``id`` after this call returns.
    qint64 refuse_bible(qint64 id, const QString& why);

    db::Database* db_ = nullptr;
    std::unique_ptr<db::SongRepository> song_repo_;
    /// Songs ``readSongFiles`` read, until they are saved or let go.
    std::vector<model::Song> read_songs_;
    std::unique_ptr<db::ServiceRepository> service_repo_;
    std::unique_ptr<db::BibleRepository> bible_repo_;

    SongListModel songs_model_;
    BibleListModel bible_model_;
    BibleListModel enabled_bible_model_;
    BibleVerseListModel bible_verses_model_;
    ServiceListModel services_model_;
    QString shown_tab_;
    QStringList tab_order_;
    QStringList hidden_tabs_;
    int tabs_shown_;

    std::optional<std::int64_t> selected_bible_id_;
    QString selected_bible_name_;
    QString selected_bible_abbreviation_;
    QString selected_bible_book_;
    int selected_bible_chapter_ = 0;
    /// The service marked open in the list: the one open in the library
    /// show (``set_open_service``).
    std::optional<std::int64_t> open_service_id_;

    std::function<bool()> may_write_;
    std::function<bool()> may_take_shipped_;
    QString shipped_bibles_dir_ = QLatin1String(k_shipped_bibles_dir);
    /// Counts each database attached or let go: what a copy of the shipped
    /// Bibles into one says is not taken for another.
    std::uint64_t generation_ = 0;
    /// The latest copy of the shipped Bibles; closed once over or stopped.
    std::shared_ptr<BibleWrite> bible_take_;
    /// The Bible imports not yet over.
    std::vector<std::shared_ptr<BibleWrite>> bible_imports_;
    /// The last request id given out (importSongs, readSongFiles,
    /// importBible).
    qint64 last_request_ = 0;
    /// Song files read: only the latest read is told.
    OffGuiLatest song_reads_;
    /// Copies the shipped Bibles in, one job at a time.
    QThreadPool workers_;
    /// Reads the song files imported, one job at a time.
    QThreadPool imports_;
    /// Reads the Bibles imported and writes them, one at a time; neither
    /// behind the shipped Bibles' copy nor before a song import.
    QThreadPool bible_imports_pool_;
};

} // namespace seventhslide::app
