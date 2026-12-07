// The song, Bible and service library (see the header).

#include "library_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"

#include "qml_ids.hpp"
#include "qvariant_json.hpp"
#include "local_file_path.hpp"
#include "service_rows.hpp"
#include "song_editor_fields.hpp"

#include <seventhslide/db/bible_lookup.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/parse/bible.hpp>
#include <seventhslide/parse/song_import.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QCollator>
#include <QDateTime>
#include <QLocale>
#include <QMetaObject>
#include <QScopeGuard>
#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

const QString k_tab_setting = QStringLiteral("library/tab");
const QString k_tab_order_setting = QStringLiteral("library/tabOrder");
const QString k_hidden_tabs_setting = QStringLiteral("library/hiddenTabs");
const QString k_tabs_shown_setting = QStringLiteral("library/tabsShown");

/// How many tabs the strip shows at once, as stored; unset or nonsense is six.
int normalized_tabs_shown(int count)
{
    return count > 0 ? count : 6;
}

/// A tab's id as stored: trimmed and lower case; unset is ``songs``. Which
/// ids exist is the panel's to know, and it shows Songs for one it has not.
QString normalized_tab(const QString& tab)
{
    const auto id = tab.trimmed().toLower();
    return id.isEmpty() ? QStringLiteral("songs") : id;
}

QVariantMap json_object_to_qvariant(const nlohmann::json& object)
{
    const auto v = to_qvariant(object);
    return v.isValid() ? v.toMap() : QVariantMap{};
}

}  // namespace

void LibraryController::attach(db::Database& db)
{
    stop_taking_bibles();
    db_ = &db;
    song_repo_ = std::make_unique<db::SongRepository>(db);
    service_repo_ = std::make_unique<db::ServiceRepository>(db);
    bible_repo_ = std::make_unique<db::BibleRepository>(db);
    ++generation_;
    // Once the open has settled, so whether this computer only views the
    // library, or joined it, is known.
    QMetaObject::invokeMethod(
        this,
        [this, generation = generation_] {
            if (generation == generation_) {
                take_shipped_bibles();
            }
        },
        Qt::QueuedConnection);
}

void LibraryController::detach()
{
    stop_taking_bibles();
    ++generation_;
    bible_repo_.reset();
    service_repo_.reset();
    song_repo_.reset();
    db_ = nullptr;
    selected_bible_id_.reset();
    selected_bible_name_.clear();
    selected_bible_abbreviation_.clear();
    selected_bible_book_.clear();
    selected_bible_chapter_ = 0;
}

LibraryController::LibraryController(QObject* parent)
    : QObject(parent)
    , songs_model_(this)
    , bible_model_(this)
    , enabled_bible_model_(this)
    , bible_verses_model_(this)
    , services_model_(this)
    , shown_tab_(normalized_tab(QSettings().value(k_tab_setting).toString()))
    , tab_order_(QSettings().value(k_tab_order_setting).toStringList())
    , hidden_tabs_(QSettings().value(k_hidden_tabs_setting).toStringList())
    , tabs_shown_(normalized_tabs_shown(QSettings().value(k_tabs_shown_setting).toInt()))
{
    workers_.setMaxThreadCount(1);
    imports_.setMaxThreadCount(1);
    bible_imports_pool_.setMaxThreadCount(1);
}

LibraryController::~LibraryController()
{
    // A copy still running posts to this object: it is done before it goes.
    stop_taking_bibles();
    workers_.waitForDone();
    imports_.waitForDone();
    bible_imports_pool_.waitForDone();
}

void LibraryController::setShownTab(const QString& tab)
{
    const auto next = normalized_tab(tab);
    if (shown_tab_ == next) {
        return;
    }
    shown_tab_ = next;
    QSettings().setValue(k_tab_setting, shown_tab_);
    emit shownTabChanged();
}

void LibraryController::setTabOrder(const QStringList& order)
{
    if (tab_order_ == order) {
        return;
    }
    tab_order_ = order;
    QSettings().setValue(k_tab_order_setting, tab_order_);
    emit tabLayoutChanged();
}

void LibraryController::setHiddenTabs(const QStringList& hidden)
{
    if (hidden_tabs_ == hidden) {
        return;
    }
    hidden_tabs_ = hidden;
    QSettings().setValue(k_hidden_tabs_setting, hidden_tabs_);
    emit tabLayoutChanged();
}

void LibraryController::setTabsShown(int count)
{
    const int next = normalized_tabs_shown(count);
    if (tabs_shown_ == next) {
        return;
    }
    tabs_shown_ = next;
    QSettings().setValue(k_tabs_shown_setting, tabs_shown_);
    emit tabLayoutChanged();
}

void LibraryController::refresh_services()
{
    if (!service_repo_) {
        services_model_.set_services({});
        return;
    }
    services_model_.set_services(service_repo_->list_services());
    services_model_.set_open_service_id(open_service_id_);
}

void LibraryController::set_open_service(std::optional<std::int64_t> service_id)
{
    open_service_id_ = service_id;
    services_model_.set_open_service_id(service_id);
}

void LibraryController::refresh_bibles()
{
    if (!bible_repo_) {
        bible_model_.set_bibles({});
        enabled_bible_model_.set_bibles({});
        return;
    }
    auto all = bible_repo_->list_all();
    std::vector<model::Bible> enabled;
    std::ranges::copy_if(all, std::back_inserter(enabled),
                         [](const model::Bible& b) { return b.enabled && b.id; });
    const auto selected = std::ranges::find_if(enabled, [this](const model::Bible& b) {
        return selected_bible_id_ && b.id == selected_bible_id_;
    });
    if (selected != enabled.end()) {
        // Still offered: its name or abbreviation may have changed.
        selected_bible_name_ = QString::fromStdString(selected->name);
        selected_bible_abbreviation_ = QString::fromStdString(selected->abbreviation);
        emit bibleBrowseChanged();
    } else if (!enabled.empty()) {
        // None yet, or the selected one was deleted or switched off.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): enabled holds only Bibles with an id.
        selectBible(*enabled.front().id);
    } else if (selected_bible_id_) {
        selectBible(-1);
    }
    bible_model_.set_bibles(std::move(all));
    enabled_bible_model_.set_bibles(std::move(enabled));
}

void LibraryController::take_shipped_bibles()
{
    if (!bible_repo_ || db_ == nullptr || db_->is_memory() || !may_write() || !may_take_shipped()
        || (bible_take_ && !bible_take_->closed())
        || shipped_bible_abbreviations(shipped_bibles_dir_).empty()) {
        return;
    }
    try {
        if (bible_repo_->bundled_taken()) {
            return;
        }
    } catch (const std::exception& ex) {
        qWarning("SeventhSlide: could not read whether the shipped Bibles were copied in: %s",
                 ex.what());
        return;
    }
    auto take = std::make_shared<BibleWrite>();
    bible_take_ = take;
    // The checks above hold while the take is open: attach and detach stop
    // it, and so does recheck_taking_bibles once they no longer hold.
    workers_.start([this, take, database = db_->path(), dir = shipped_bibles_dir_,
                    generation = generation_] {
        const auto took = [this, generation] {
            QMetaObject::invokeMethod(
                this, [this, generation] { took_shipped_bible(generation); },
                Qt::QueuedConnection);
        };
        if (!take->closed()) {
            (void)take_shipped_bibles_into(database, read_shipped_bibles(dir), *take, took);
        }
        took();
    });
}

void LibraryController::recheck_taking_bibles()
{
    if (bible_take_ && !bible_take_->closed() && (!may_write() || !may_take_shipped())) {
        bible_take_->stop();
    }
    if (!may_write()) {
        for (const auto& write : bible_imports_) {
            write->stop();
        }
    }
}

void LibraryController::stop_taking_bibles()
{
    if (bible_take_) {
        bible_take_->stop();
    }
    for (const auto& write : bible_imports_) {
        write->stop();
    }
    bible_imports_.clear();
}

bool LibraryController::taking_bibles() const
{
    return (bible_take_ && bible_take_->holding())
           || std::ranges::any_of(bible_imports_,
                                  [](const auto& write) { return write->holding(); });
}

void LibraryController::took_shipped_bible(std::uint64_t generation)
{
    // For a library that has gone: the next one reads its own.
    if (generation != generation_) {
        return;
    }
    refresh_bibles();
    recheck_taking_bibles();
}

void LibraryController::refresh_songs()
{
    if (!song_repo_) {
        songs_model_.set_songs({});
        return;
    }
    songs_model_.set_songs(song_repo_->list_searchable());
}

void LibraryController::refresh_songs(const std::set<std::string>& uids)
{
    if (!song_repo_) {
        songs_model_.set_songs({});
        return;
    }
    // A song deleted has no uid left to find it by: gone is what the list
    // holds and the library does not.
    const auto here = song_repo_->list_ids();
    std::vector<std::int64_t> gone;
    for (const auto id : songs_model_.song_ids()) {
        if (!std::ranges::binary_search(here, id)) {
            gone.push_back(id);
        }
    }
    songs_model_.change_songs(song_repo_->list_searchable(uids), gone);
}

void LibraryController::song_changed(std::int64_t song_id)
{
    if (auto song = song_repo_->get(song_id)) {
        songs_model_.change_songs({std::move(*song)}, {});
    } else {
        songs_model_.change_songs({}, {song_id});
    }
}

QVariantMap LibraryController::getSong(qint64 song_id)
try {
    if (!song_repo_ || song_id < 0) {
        return {};
    }
    const auto song = song_repo_->get(song_id);
    if (!song) {
        return {};
    }
    auto out = song_to_qml(*song);
    out.insert(QStringLiteral("songId"), song_id);
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QVariantMap LibraryController::createSong(const QString& title,
                                             const QString& lyrics,
                                             const QString& verse_order,
                                             const QVariantMap& meta)
try {
    QVariantMap out;
    if (!song_repo_) {
        out.insert(QStringLiteral("error"), refusal::no_library());
        return out;
    }

    SongWords text;
    if (const auto err = read_song_words(title, lyrics, verse_order, text)) {
        out.insert(QStringLiteral("error"), *err);
        return out;
    }
    auto song = song_with_qml_fields({}, meta);
    song.title = std::move(text.title);
    song.lyrics = std::move(text.lyrics);
    song.verse_order = std::move(text.verse_order);
    const auto id = song_repo_->insert(song);
    song_changed(id);
    out.insert(QStringLiteral("songId"), static_cast<qint64>(id));
    return out;
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), app::report_entry_error(__func__, ex)}};
}

QString LibraryController::updateSong(qint64 song_id,
                                         const QString& title,
                                         const QString& lyrics,
                                         const QString& verse_order,
                                         const QVariantMap& meta)
try {
    if (!song_repo_) {
        return refusal::no_library();
    }
    if (song_id < 0) {
        return refusal::song_gone();
    }
    auto song = song_repo_->get(song_id);
    if (!song) {
        return refusal::song_gone();
    }

    SongWords text;
    if (const auto err = read_song_words(title, lyrics, verse_order, text)) {
        return *err;
    }
    auto edited = song_with_qml_fields(*song, meta);
    edited.title = std::move(text.title);
    edited.lyrics = std::move(text.lyrics);
    edited.verse_order = std::move(text.verse_order);
    song_repo_->update(edited);
    song_changed(song_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString LibraryController::delete_song(qint64 song_id)
{
    return deleteSongs({song_id});
}

QString LibraryController::deleteSongs(const QVariantList& song_ids)
try {
    if (!song_repo_) {
        return refusal::no_library();
    }
    const auto ids = parse_id_list(song_ids);
    if (!ids) {
        return refusal::song_gone();
    }
    std::vector<std::int64_t> removed;
    {
        db::Transaction tx(*db_);
        for (const auto id : *ids) {
            // One already gone (deleted on another computer) is passed over.
            if (song_repo_->remove(id)) {
                removed.push_back(id);
            }
        }
        tx.commit();
    }
    if (removed.empty()) {
        return refusal::song_gone();
    }
    songs_model_.change_songs({}, removed);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

bool LibraryController::selectBible(qint64 bible_id)
try {
    selected_bible_id_.reset();
    selected_bible_name_.clear();
    selected_bible_abbreviation_.clear();
    selected_bible_book_.clear();
    selected_bible_chapter_ = 0;
    bible_verses_model_.clear();
    if (!bible_repo_ || bible_id < 0) {
        emit bibleBrowseChanged();
        return false;
    }
    selected_bible_id_ = bible_id;
    if (const auto bible = bible_repo_->get(*selected_bible_id_)) {
        selected_bible_name_ = QString::fromStdString(bible->name);
        selected_bible_abbreviation_ = QString::fromStdString(bible->abbreviation);
    }
    emit bibleBrowseChanged();
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

QVariantMap LibraryController::resolveBibleRef(const QString& reference)
try {
    QVariantMap out;
    out.insert(QStringLiteral("success"), false);

    auto fail = [&](const QString& message) -> QVariantMap {
        bible_verses_model_.clear();
        out.insert(QStringLiteral("message"), message);
        return out;
    };

    if (!bible_repo_ || !selected_bible_id_) {
        return fail(refusal::no_bible_chosen());
    }

    const auto found = db::resolve_reference(*bible_repo_, *selected_bible_id_,
                                             reference.toStdString());
    if (!found.ok) {
        return fail(QString::fromStdString(found.message));
    }

    // Align the browse selection, so playBible and the rundown's addBible
    // work on it afterwards.
    selected_bible_book_ = QString::fromStdString(found.book);
    selected_bible_chapter_ = found.chapter;
    bible_verses_model_.set_verses(found.verses);

    QVariantList verse_rows;
    verse_rows.reserve(static_cast<int>(found.verses.size()));
    for (const auto& v : found.verses) {
        QVariantMap row;
        row.insert(QStringLiteral("verse_num"), v.verse_num);
        row.insert(QStringLiteral("text"), QString::fromStdString(v.text));
        verse_rows.push_back(row);
    }

    out.insert(QStringLiteral("success"), true);
    out.insert(QStringLiteral("bible_id"), static_cast<qint64>(*selected_bible_id_));
    out.insert(QStringLiteral("book"), selected_bible_book_);
    out.insert(QStringLiteral("chapter"), found.chapter);
    out.insert(QStringLiteral("verse_start"), found.verse_start);
    out.insert(QStringLiteral("verse_end"), found.verse_end);
    out.insert(QStringLiteral("ref"), QString::fromStdString(found.ref));
    out.insert(QStringLiteral("verses"), verse_rows);
    emit bibleBrowseChanged();
    return out;
} catch (const std::exception& ex) {
    // Runs on every keystroke of the search field, which answers a reference
    // that does not resolve with books to choose from, not with its
    // "message". A library that cannot be read is not such a reference, so
    // the shell says so, once; the field carries on as for one that did not
    // resolve.
    bible_verses_model_.clear();
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {{QStringLiteral("success"), false}};
}

QStringList LibraryController::suggestBibleBooks(const QString& prefix)
try {
    QStringList out;
    if (!bible_repo_ || !selected_bible_id_) {
        return out;
    }
    const QString trimmed = prefix.trimmed();
    if (trimmed.isEmpty()) {
        return out;
    }
    const auto books = bible_repo_->list_books(*selected_bible_id_);
    const auto hits = parse::suggest_bible_books(books, trimmed.toStdString());
    out.reserve(static_cast<qsizetype>(std::min<std::size_t>(hits.size(), 12)));
    for (const auto& book : hits) {
        out.push_back(QString::fromStdString(book));
        if (out.size() >= 12) {
            break;
        }
    }
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QString LibraryController::renameBible(qint64 bible_id, const QString& name)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0) {
        return refusal::bible_gone();
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal::name_required();
    }
    if (!bible_repo_->rename(bible_id, trimmed.toStdString())) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString LibraryController::setBibleAbbreviation(qint64 bible_id, const QString& abbreviation)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0 || !bible_repo_->set_abbreviation(bible_id, abbreviation.toStdString())) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString LibraryController::setBibleEnabled(qint64 bible_id, bool enabled)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0 || !bible_repo_->set_enabled(bible_id, enabled)) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString LibraryController::deleteBible(qint64 bible_id)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0) {
        return refusal::bible_gone();
    }
    if (!bible_repo_->remove(bible_id)) {
        return refusal::bible_gone();
    }
    if (selected_bible_id_ && *selected_bible_id_ == bible_id) {
        selectBible(-1);
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

namespace {

/// The song file at ``raw``. The user is told a file is damaged; what the
/// parser said of it stays in the log.
parse::SongFile read_song_file_logged(const QString& raw)
{
    auto file = parse::read_song_file(local_path_from_qml(raw));
    if (!file.detail.empty()) {
        qWarning("SeventhSlide: %s: %s", file.name.c_str(), file.detail.c_str());
    }
    return file;
}

/// The song files at ``paths``, read.
std::vector<parse::SongFile> read_song_files(const QStringList& paths)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("Reading song files");
    std::vector<parse::SongFile> out;
    out.reserve(static_cast<std::size_t>(paths.size()));
    for (const auto& raw : paths) {
        out.push_back(read_song_file_logged(raw));
    }
    return out;
}

/// The Bible in the file at ``path``.
parse::ParsedBible read_bible_file(const std::filesystem::path& path)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("Reading a Bible file");
    return parse::parse_bible_file(path);
}

/// What ``importBible`` tells of a Bible written off the window's thread.
struct BibleImported {
    /// None when the file has no verse, or the write was stopped.
    std::optional<std::int64_t> id;
    std::string name;
    int verses = 0;
};

[[nodiscard]] QVariantMap import_failed(const QString& why)
{
    return {{QStringLiteral("error"), why}};
}

[[nodiscard]] QString no_verses()
{
    return LibraryController::tr("That file has no verses SeventhSlide can read.");
}

/// The library an import was asked for has closed, or another opened.
[[nodiscard]] QString library_changed()
{
    return LibraryController::tr("The library changed before the import was done.");
}

}  // namespace

qint64 LibraryController::importSongs(const QStringList& local_paths)
{
    const qint64 id = ++last_request_;
    run_off_gui(
        this, imports_, [local_paths] { return read_song_files(local_paths); },
        [this, id, generation = generation_](OffGui<std::vector<parse::SongFile>> files) {
            emit songsImported(id, save_song_files(std::move(files), generation));
        });
    return id;
}

QVariantMap LibraryController::save_song_files(OffGui<std::vector<parse::SongFile>> files,
                                               std::uint64_t generation)
try {
    QVariantMap out;
    const auto failed = [&out](const QString& why) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("count"), 0);
        out.insert(QStringLiteral("errors"), QStringList{why});
        return out;
    };
    if (files.error) {
        return failed(files.error_text("importSongs"));
    }
    if (generation != generation_) {
        return failed(library_changed());
    }
    if (!song_repo_ || !files.value) {
        return failed(refusal::no_library());
    }
    QStringList errors;
    QStringList warnings;
    int count = 0;
    {
        // One commit for the whole import rather than one per song.
        db::Transaction tx(*db_);
        for (auto& file : *files.value) {
            const auto name = QString::fromStdString(file.name);
            if (!file.error.empty()) {
                errors.push_back(
                    (file.format_name.empty()
                         ? name
                         : name + " (" + QString::fromStdString(file.format_name) + ")")
                    + ": " + QString::fromStdString(file.error));
                continue;
            }
            try {
                for (auto& imported : file.songs) {
                    (void)song_repo_->insert(imported.song);
                    ++count;
                    for (const auto& warning : imported.warnings) {
                        warnings.push_back(QString::fromStdString(imported.song.title) + ": "
                                           + QString::fromStdString(warning));
                    }
                }
            } catch (const std::exception& ex) {
                errors.push_back(name + ": " + report_entry_error("importSongs", ex));
            }
        }
        tx.commit();
    }
    refresh_songs();
    out.insert(QStringLiteral("ok"), errors.isEmpty());
    out.insert(QStringLiteral("count"), count);
    out.insert(QStringLiteral("errors"), errors);
    out.insert(QStringLiteral("warnings"), warnings);
    return out;
} catch (const std::exception& ex) {
    QVariantMap out;
    out.insert(QStringLiteral("ok"), false);
    out.insert(QStringLiteral("count"), 0);
    out.insert(QStringLiteral("errors"), QStringList{app::report_entry_error("importSongs", ex)});
    return out;
}

qint64 LibraryController::readSongFiles(const QStringList& local_paths)
{
    read_songs_.clear();
    const qint64 id = ++last_request_;
    run_off_gui(
        this, imports_, song_reads_, [local_paths] { return read_song_files(local_paths); },
        [this, id, generation = generation_](const OffGui<std::vector<parse::SongFile>>& files) {
            emit songFilesRead(id, hold_song_files(files, generation));
        });
    return id;
}

QVariantList LibraryController::hold_song_files(const OffGui<std::vector<parse::SongFile>>& files,
                                                std::uint64_t generation)
try {
    read_songs_.clear();
    if (files.error) {
        emit errorOccurred(files.error_text("readSongFiles"));
        return {};
    }
    if (generation != generation_ || !files.value) {
        emit errorOccurred(library_changed());
        return {};
    }
    QVariantList unreadable;
    QVariantList rows;
    for (const auto& file : *files.value) {
        if (!file.error.empty()) {
            unreadable.push_back(QVariantMap{
                {QStringLiteral("row"), -1},
                {QStringLiteral("title"), QString::fromStdString(file.name)},
                {QStringLiteral("format"), QString::fromStdString(file.format_name)},
                {QStringLiteral("note"), QString::fromStdString(file.error)},
                {QStringLiteral("importable"), false},
            });
            continue;
        }
        for (const auto& imported : file.songs) {
            QStringList notes;
            for (const auto& warning : imported.warnings) {
                notes.push_back(QString::fromStdString(warning));
            }
            rows.push_back(QVariantMap{
                {QStringLiteral("row"), static_cast<int>(read_songs_.size())},
                {QStringLiteral("title"), QString::fromStdString(imported.song.title)},
                {QStringLiteral("format"),
                 QString::fromUtf8(parse::song_format_name(imported.format))},
                {QStringLiteral("note"), notes.join(QStringLiteral("; "))},
                {QStringLiteral("importable"), true},
            });
            read_songs_.push_back(imported.song);
        }
    }
    const QCollator& collator = db::name_collator();
    std::stable_sort(rows.begin(), rows.end(), [&](const QVariant& a, const QVariant& b) {
        return collator.compare(a.toMap().value(QStringLiteral("title")).toString(),
                                b.toMap().value(QStringLiteral("title")).toString())
            < 0;
    });
    return unreadable + rows;
} catch (const std::exception& ex) {
    read_songs_.clear();
    emit errorOccurred(app::report_entry_error("readSongFiles", ex));
    return {};
}

QVariantMap LibraryController::importReadSongs(const QVariantList& rows)
try {
    QVariantMap out;
    if (!song_repo_) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("count"), 0);
        out.insert(QStringLiteral("errors"), QStringList{refusal::no_library()});
        return out;
    }
    auto songs = std::exchange(read_songs_, {});
    int count = 0;
    {
        db::Transaction tx(*db_);
        for (const auto& row : rows) {
            const auto at = row.toInt();
            if (at >= 0 && static_cast<std::size_t>(at) < songs.size()) {
                (void)song_repo_->insert(songs[static_cast<std::size_t>(at)]);
                ++count;
            }
        }
        tx.commit();
    }
    refresh_songs();
    out.insert(QStringLiteral("ok"), true);
    out.insert(QStringLiteral("count"), count);
    out.insert(QStringLiteral("errors"), QStringList{});
    return out;
} catch (const std::exception& ex) {
    QVariantMap out;
    out.insert(QStringLiteral("ok"), false);
    out.insert(QStringLiteral("count"), 0);
    out.insert(QStringLiteral("errors"), QStringList{app::report_entry_error(__func__, ex)});
    return out;
}

void LibraryController::discardReadSongs()
{
    // A read still under way holds nothing either.
    song_reads_.drop();
    read_songs_.clear();
}

qint64 LibraryController::importBible(const QString& local_path)
{
    const qint64 id = ++last_request_;
    if (!bible_repo_ || db_ == nullptr) {
        return refuse_bible(id, refusal::no_library());
    }
    if (!may_write()) {
        return refuse_bible(id, refusal::view_only());
    }
    const auto path = local_path_from_qml(local_path);
    if (db_->is_memory()) {
        // No other connection can open it: read there, written here.
        run_off_gui(this, bible_imports_pool_, [path] { return read_bible_file(path); },
                    [this, id, generation = generation_](const OffGui<parse::ParsedBible>& bible) {
                        emit bibleImported(id, insert_bible(bible, generation));
                    });
        return id;
    }
    std::erase_if(bible_imports_, [](const auto& write) { return write->closed(); });
    auto write = std::make_shared<BibleWrite>();
    bible_imports_.push_back(write);
    run_off_gui(
        this, bible_imports_pool_,
        [path, write, database = db_->path()] {
            // However it ends, the write is over: it is let go of.
            const auto over = qScopeGuard([&write] { write->close(); });
            const auto bible = read_bible_file(path);
            BibleImported out{.name = bible.name, .verses = static_cast<int>(bible.verses.size())};
            if (!bible.verses.empty()) {
                out.id = import_bible_into(database, bible, *write);
            }
            return out;
        },
        [this, id, generation = generation_](const OffGui<BibleImported>& imported) {
            if (imported.error) {
                emit bibleImported(id, import_failed(imported.error_text("importBible")));
                return;
            }
            if (generation != generation_) {
                emit bibleImported(id, import_failed(library_changed()));
                return;
            }
            const auto& done = *imported.value;
            if (done.verses == 0) {
                emit bibleImported(id, import_failed(no_verses()));
                return;
            }
            if (!done.id) {
                // Stopped: the library may no longer be written here.
                emit bibleImported(id, import_failed(may_write() ? library_changed()
                                                                 : refusal::view_only()));
                return;
            }
            try {
                refresh_bibles();
            } catch (const std::exception& ex) {
                // It is in: told so, whatever the list says.
                (void)report_entry_error("importBible", ex);
            }
            emit bibleImported(id, {{QStringLiteral("id"), static_cast<qint64>(*done.id)},
                                    {QStringLiteral("name"), QString::fromStdString(done.name)},
                                    {QStringLiteral("verseCount"), done.verses}});
        });
    return id;
}

qint64 LibraryController::refuse_bible(qint64 id, const QString& why)
{
    // After the caller has its id.
    QMetaObject::invokeMethod(
        this, [this, id, why] { emit bibleImported(id, import_failed(why)); },
        Qt::QueuedConnection);
    return id;
}

QVariantMap LibraryController::insert_bible(const OffGui<parse::ParsedBible>& bible,
                                            std::uint64_t generation)
try {
    if (bible.error) {
        return import_failed(bible.error_text("importBible"));
    }
    if (generation != generation_ || !bible_repo_ || !bible.value) {
        return import_failed(library_changed());
    }
    const auto& parsed = *bible.value;
    if (parsed.verses.empty()) {
        return import_failed(no_verses());
    }
    const auto id = bible_repo_->import_bible(parsed.name, parsed.copyright, parsed.verses);
    refresh_bibles();
    return {{QStringLiteral("id"), static_cast<qint64>(id)},
            {QStringLiteral("name"), QString::fromStdString(parsed.name)},
            {QStringLiteral("verseCount"), static_cast<int>(parsed.verses.size())}};
} catch (const std::exception& ex) {
    return import_failed(app::report_entry_error("importBible", ex));
}

qint64 LibraryController::createService(const QString& name)
try {
    if (!service_repo_) {
        return -1;
    }
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return -1;
    }
    const auto id = service_repo_->create_service(trimmed.toStdString());
    refresh_services();
    // Made, and in the list, whether or not it opens: the rundown says why it
    // did not.
    emit serviceCreated(static_cast<qint64>(id));
    return static_cast<qint64>(id);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return -1;
}

QString LibraryController::updateService(qint64 service_id, const QVariantMap& change)
try {
    if (!service_repo_ || db_ == nullptr) {
        return refusal::no_library();
    }
    if (service_id < 0) {
        return refusal::service_gone();
    }
    if (change.isEmpty()) {
        return {};  // nothing to keep: no write, and no wait for one
    }
    const auto has = [&change](const char* key) { return change.contains(QLatin1String(key)); };
    const auto value = [&change](const char* key) { return change.value(QLatin1String(key)); };
    std::optional<QString> name;
    if (has("name")) {
        name = value("name").toString().trimmed();
        if (name->isEmpty()) {
            return refusal::name_required();
        }
    }
    std::optional<std::string> at;
    if (has("at")) {
        const auto text = value("at").toString();
        at = db::service_at_from_text(text.toStdString());
        if (!at) {
            return tr("“%1” is not a date and time.").arg(text.trimmed());
        }
    }
    std::optional<std::vector<std::string>> tags;
    if (has("tags")) {
        tags.emplace();
        for (const auto& tag : value("tags").toStringList()) {
            tags->push_back(tag.toStdString());
        }
    }
    std::optional<nlohmann::json> fades;
    if (has("audioFades")) {
        fades = model::set_service_audio_fades(to_json(value("audioFades")));
    }
    std::optional<theme::OutputThemeMap> themes;
    if (has("themeMap")) {
        const auto map = value("themeMap");
        themes = map.isValid() && !map.isNull() ? theme::service_themes_from_json(to_json(map))
                                                : theme::OutputThemeMap{};
    }

    {
        // Looked for with the library held for writing: one another
        // connection deletes meanwhile is not saved to as if it were there.
        db::Transaction tx(*db_);
        if (!service_repo_->get_service(service_id)) {
            return refusal::service_gone();
        }
        if (name) {
            service_repo_->rename_service(service_id, name->toStdString());
        }
        if (at) {
            service_repo_->set_service_at(service_id, *at);
        }
        if (tags) {
            service_repo_->set_service_tags(service_id, *tags);
        }
        if (fades) {
            service_repo_->set_service_audio_fades(service_id, *fades);
        }
        if (themes) {
            service_repo_->set_service_theme_map(service_id, themes->to_json());
        }
        tx.commit();
    }

    if (name || at || tags) {
        refresh_services();
    }
    if (name || fades || themes) {
        emit serviceChanged(service_id);
    }
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QVariantMap LibraryController::serviceDetails(qint64 service_id)
try {
    if (!service_repo_ || service_id < 0) {
        return {};
    }
    const auto svc = service_repo_->get_service(service_id);
    if (!svc) {
        return {};
    }
    const QDateTime at = QDateTime::fromString(QString::fromStdString(svc->service_at),
                                               QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
    QStringList tags;
    for (const auto& t : svc->tags) {
        tags.push_back(QString::fromStdString(t));
    }
    return {
        {QStringLiteral("name"), QString::fromStdString(svc->name)},
        {QStringLiteral("date"), at.isValid() ? at.date().toString(Qt::ISODate) : QString()},
        {QStringLiteral("time"), at.isValid() ? at.time().toString(QStringLiteral("HH:mm")) : QString()},
        {QStringLiteral("timeLabel"),
         at.isValid() ? QLocale().toString(at.time(), QLocale::ShortFormat) : QString()},
        {QStringLiteral("tags"), tags},
        {QStringLiteral("audioFades"), json_object_to_qvariant(svc->audio_fades)},
    };
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

int LibraryController::serviceItemCount(qint64 service_id)
try {
    if (!service_repo_ || service_id < 0) {
        return 0;
    }
    return service_repo_->item_count(service_id);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return 0;
}

QVariantMap LibraryController::getServiceThemeMap(qint64 service_id)
try {
    if (!service_repo_ || service_id < 0) {
        return {};
    }
    const auto svc = service_repo_->get_service(service_id);
    if (!svc) {
        return {};
    }
    return json_object_to_qvariant(theme::service_themes_from_json(svc->theme_map).to_json());
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QString LibraryController::deleteService(qint64 service_id)
try {
    if (!service_repo_) {
        return refusal::no_library();
    }
    if (service_id < 0) {
        return refusal::service_gone();
    }
    if (!service_repo_->delete_service(service_id)) {
        return refusal::service_gone();
    }
    refresh_services();
    emit serviceDeleted(service_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

std::optional<model::Song> LibraryController::song(qint64 song_id) const
{
    if (!song_repo_ || song_id < 0) {
        return std::nullopt;
    }
    return song_repo_->get(song_id);
}

std::optional<model::Service> LibraryController::service(qint64 service_id) const
{
    if (!service_repo_ || service_id < 0) {
        return std::nullopt;
    }
    return service_repo_->get_service(service_id);
}

std::unique_ptr<IRundownRows> LibraryController::service_rows(qint64 service_id) const
{
    if (db_ == nullptr || !service(service_id)) {
        return nullptr;
    }
    return std::make_unique<ServiceRows>(*db_, service_id);
}

std::optional<model::BiblePassage> LibraryController::bible_passage(qint64 bible_id,
                                                                   const QString& book_name,
                                                                   int chapter,
                                                                   int verse_start,
                                                                   int verse_end) const
{
    if (!bible_repo_ || bible_id < 0) {
        return std::nullopt;
    }
    return bible_repo_->passage(bible_id, book_name.toStdString(), chapter, verse_start,
                                verse_end);
}

} // namespace seventhslide::app
