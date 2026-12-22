#pragma once

// The library's Bibles.
//
// Owns the Bible repository over the open database and the list models QML
// binds to: every Bible, the ones switched on, and the verses of the browse
// selection. It imports a Bible file, and takes the library's copy of the
// shipped Bibles. It touches no show: a show's live and rundown controllers
// read the browse selection to play a passage or add it.
//
// SessionFacade owns one and exposes it as `session.bibles`.

#include "library_models.hpp"
#include "off_gui.hpp"
#include "shipped_bibles.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/parse/bible.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace seventhslide::app {

class BibleLibraryController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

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

public:
    explicit BibleLibraryController(QObject* parent = nullptr);
    ~BibleLibraryController() override;

    /// Point the Bibles at a newly opened database, or let go of one that
    /// is closing. The repository lives exactly as long as the database
    /// does. Once an open has settled, the library takes its copy of the
    /// shipped Bibles if it has not had it.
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

    /// Re-read the Bible lists and keep the browse selection on a Bible that
    /// is switched on: the one selected, else the one last used on this
    /// computer, else the first.
    void refresh_bibles();

    /// Browse ``bible_id`` (-1 for none). The library opens on it next time
    /// on this computer.
    Q_INVOKABLE bool selectBible(qint64 bible_id);

    /// Resolve free-text ref (``John 3:16``) against the selected bible. On
    /// success: updates browse selection + verse
    /// list and returns {success, book, chapter, verse_start, verse_end, ref, ...}.
    /// Empty / invalid refs clear the verse list and say why in "message". A
    /// library that cannot be read answers {success: false} and says so by
    /// ``errorOccurred``.
    Q_INVOKABLE QVariantMap resolveBibleRef(const QString& reference);

    /// The books of the selected bible to offer for the reference being
    /// typed (bible_book_suggestions).
    Q_INVOKABLE QStringList suggestBibleBooks(const QString& text);
    /// ``text`` with ``book`` in place of the book typed, keeping the chapter
    /// and verse (with_bible_book).
    Q_INVOKABLE [[nodiscard]] static QString withBibleBook(const QString& text, const QString& book);

    /// Rename a bible translation. Empty return = ok.
    Q_INVOKABLE QString renameBible(qint64 bible_id, const QString& name);

    /// Set a translation's short name. Empty return = ok.
    Q_INVOKABLE QString setBibleAbbreviation(qint64 bible_id, const QString& abbreviation);
    /// Switch a translation on or off. Empty return = ok.
    Q_INVOKABLE QString setBibleEnabled(qint64 bible_id, bool enabled);

    /// Delete a bible (+ verses). Empty return = ok.
    Q_INVOKABLE QString deleteBible(qint64 bible_id);

    /// Import one Zefania/OSIS/OpenSong bible XML, read and written off the
    /// window's thread (a library held only in memory is written here).
    /// Returns a request id at once; ``bibleImported`` tells {id, name,
    /// verseCount} or {error}.
    Q_INVOKABLE qint64 importBible(const QString& local_path);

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

    /// C++ access for the rest of the application (the web remote looks up
    /// references in it).
    [[nodiscard]] db::BibleRepository* bible_repo() noexcept { return bible_repo_.get(); }
    /// Verses ``verse_start``..``verse_end`` of ``book_name`` ``chapter`` in
    /// Bible ``bible_id``; nullopt without a library or such a passage.
    [[nodiscard]] std::optional<model::BiblePassage> bible_passage(qint64 bible_id,
                                                                 const QString& book_name,
                                                                 int chapter,
                                                                 int verse_start,
                                                                 int verse_end) const;

    // ---- For tests ----------------------------------------------------
    /// A copy of the shipped Bibles, or a Bible import, has the library
    /// open, to write or wait to.
    [[nodiscard]] bool taking_bibles() const;

signals:
    /// The Bible browse selection moved.
    void bibleBrowseChanged();
    /// An entry point failed and has no return value to carry the reason:
    /// the shell shows ``message`` to the operator (see entry_error.hpp).
    void errorOccurred(const QString& message);
    /// What ``importBible`` request ``requestId`` came to.
    void bibleImported(qint64 requestId, const QVariantMap& result);

private:
    [[nodiscard]] bool may_write() const { return !may_write_ || may_write_(); }
    [[nodiscard]] bool may_take_shipped() const { return !may_take_shipped_ || may_take_shipped_(); }
    /// A shipped Bible is in the library ``generation`` was, or all are.
    void took_shipped_bible(std::uint64_t generation);
    /// ``bible`` read for the library ``generation`` was, written here (a
    /// library held only in memory): ``bibleImported``' result.
    QVariantMap insert_bible(const OffGui<parse::ParsedBible>& bible, std::uint64_t generation);
    /// Tell ``bibleImported`` for request ``id`` after this call returns.
    qint64 refuse_bible(qint64 id, const QString& why);

    db::Database* db_ = nullptr;
    std::unique_ptr<db::BibleRepository> bible_repo_;

    BibleListModel bible_model_;
    BibleListModel enabled_bible_model_;
    BibleVerseListModel bible_verses_model_;

    std::optional<std::int64_t> selected_bible_id_;
    QString selected_bible_name_;
    QString selected_bible_abbreviation_;
    QString selected_bible_book_;
    int selected_bible_chapter_ = 0;

    std::function<bool()> may_write_;
    std::function<bool()> may_take_shipped_;
    QString shipped_bibles_dir_ = QLatin1String(k_shipped_bibles_dir);
    /// Counts each database attached or let go: what a copy of the shipped
    /// Bibles into one, or an import for one, says is not taken for another.
    std::uint64_t generation_ = 0;
    /// The latest copy of the shipped Bibles; closed once over or stopped.
    std::shared_ptr<BibleWrite> bible_take_;
    /// The Bible imports not yet over.
    std::vector<std::shared_ptr<BibleWrite>> bible_imports_;
    /// The last request id given out (importBible).
    qint64 last_request_ = 0;
    /// Copies the shipped Bibles in, one job at a time.
    QThreadPool workers_;
    /// Reads the Bibles imported and writes them, one at a time; never
    /// behind the shipped Bibles' copy.
    QThreadPool bible_imports_pool_;
};

} // namespace seventhslide::app
