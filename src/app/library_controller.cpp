// The song and service library (see the header).

#include "library_controller.hpp"

#include "bible_library_controller.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"

#include "qml_ids.hpp"
#include "qvariant_json.hpp"
#include "local_file_path.hpp"
#include "service_rows.hpp"
#include "song_editor_fields.hpp"
#include "timer_fields.hpp"

#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/timer_names.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/parse/song_import.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QCollator>
#include <QDateTime>
#include <QLocale>
#include <QVariant>

#include <algorithm>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

QVariantMap json_object_to_qvariant(const nlohmann::json& object)
{
    const auto v = to_qvariant(object);
    return v.isValid() ? v.toMap() : QVariantMap{};
}

}  // namespace

void LibraryController::attach(db::Database& db)
{
    db_ = &db;
    song_repo_ = std::make_unique<db::SongRepository>(db);
    service_repo_ = std::make_unique<db::ServiceRepository>(db);
    ++generation_;
}

void LibraryController::detach()
{
    ++generation_;
    service_repo_.reset();
    song_repo_.reset();
    db_ = nullptr;
}

LibraryController::LibraryController(QObject* parent)
    : QObject(parent)
    , songs_model_(this)
    , services_model_(this)
{
    imports_.setMaxThreadCount(1);
}

LibraryController::~LibraryController()
{
    // A song file read still running posts to this object: it is done
    // before it goes.
    imports_.waitForDone();
}

void LibraryController::set_may_take_shipped(std::function<bool()> may_take)
{
    if (bibles_ != nullptr) {
        bibles_->set_may_take_shipped(std::move(may_take));
    }
}

void LibraryController::recheck_taking_bibles()
{
    if (bibles_ != nullptr) {
        bibles_->recheck_taking_bibles();
    }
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
    open_service_uid_ =
        db_ != nullptr && service_id
            ? db::RecordUids(*db_).uid_of("services", *service_id).value_or(std::string())
            : std::string();
    services_model_.set_open_service_id(service_id);
}

std::optional<std::int64_t> LibraryController::open_service_now() const
{
    return db_ != nullptr && !open_service_uid_.empty()
               ? db::RecordUids(*db_).id_of("services", open_service_uid_)
               : std::nullopt;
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
    const auto uid = db::RecordUids(*db_).uid_of("songs", song_id);
    if (!uid) {
        return {};
    }
    auto out = song_to_qml(*song);
    out.insert(QStringLiteral("songId"), song_id);
    out.insert(QStringLiteral("uid"), QString::fromStdString(*uid));
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

qint64 LibraryController::songIdFor(const QString& uid)
try {
    return db_ != nullptr ? db::RecordUids(*db_).id_of("songs", uid.toStdString()).value_or(0) : 0;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return 0;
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
    if (!meta.contains(QStringLiteral("themeMap")) && edited.verse_order != song->verse_order) {
        edited.theme_map = theme::song_theme_map_with_order(edited.theme_map, edited.verse_order);
    }
    song_repo_->update(edited);
    song_changed(song_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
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

namespace {

/// What an import of ``count`` songs tells QML: {ok, count, errors,
/// warnings}; ok when there is no error.
QVariantMap import_result(int count, const QStringList& errors, const QStringList& warnings = {})
{
    return {{QStringLiteral("ok"), errors.isEmpty()},
            {QStringLiteral("count"), count},
            {QStringLiteral("errors"), errors},
            {QStringLiteral("warnings"), warnings}};
}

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
    if (files.error) {
        return import_result(0, {files.error_text("importSongs")});
    }
    if (generation != generation_) {
        return import_result(0, {library_changed()});
    }
    if (!song_repo_ || !files.value) {
        return import_result(0, {refusal::no_library()});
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
    return import_result(count, errors, warnings);
} catch (const std::exception& ex) {
    return import_result(0, {report_entry_error("importSongs", ex)});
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
    if (!song_repo_) {
        return import_result(0, {refusal::no_library()});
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
    return import_result(count, {});
} catch (const std::exception& ex) {
    return import_result(0, {report_entry_error(__func__, ex)});
}

void LibraryController::discardReadSongs()
{
    // A read still under way holds nothing either.
    song_reads_.drop();
    read_songs_.clear();
}

qint64 LibraryController::createService(const QString& name)
try {
    const auto id = create_service(name);
    // Made, and in the list, whether or not it opens: the rundown says why it
    // did not.
    if (id >= 0) {
        emit serviceCreated(id);
    }
    return id;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return -1;
}

qint64 LibraryController::create_service(const QString& name)
{
    const auto trimmed = name.trimmed();
    if (!service_repo_ || trimmed.isEmpty()) {
        return -1;
    }
    const auto id = service_repo_->create_service(trimmed.toStdString());
    refresh_services();
    return static_cast<qint64>(id);
}

qint64 LibraryController::duplicate_service(qint64 service_id, const QString& name)
{
    const auto trimmed = name.trimmed();
    if (!service_repo_ || trimmed.isEmpty()) {
        return -1;
    }
    const auto id = service_repo_->duplicate_service(service_id, trimmed.toStdString());
    if (!id) {
        return -1;
    }
    refresh_services();
    emit timersChanged();  // it has its own
    return static_cast<qint64>(*id);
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
    std::optional<std::vector<model::Timer>> timers;
    std::vector<std::string> timers_removed;
    if (has("timers")) {
        const auto said = value("timers").toMap();
        timers.emplace();
        for (const auto& fields : said.value(QStringLiteral("kept")).toList()) {
            timers->push_back(timer_from_fields(fields.toMap()));
            if (timers->back().name.empty()) {
                return refusal::name_required();
            }
        }
        for (const auto& uid : said.value(QStringLiteral("removed")).toStringList()) {
            timers_removed.push_back(uid.toStdString());
        }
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
        if (timers) {
            db::TimerRepository repo(*db_);
            repo.save_service(service_id, *timers, timers_removed);
            // One of them may have come from another computer meanwhile.
            if (const auto shared = db::shared_timer_name(repo.list(service_id)); !shared.empty()) {
                return timer_name_taken(QString::fromStdString(shared));
            }
        }
        tx.commit();
    }

    if (name || at || tags) {
        refresh_services();
    }
    if (name || fades || themes) {
        emit serviceChanged(service_id);
    }
    if (at) {
        emit serviceDateChanged(service_id);
    }
    if (timers) {
        emit timersChanged();
    }
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QStringList LibraryController::withServiceTag(const QStringList& tags, const QString& tag)
{
    std::vector<std::string> list;
    list.reserve(static_cast<std::size_t>(tags.size()) + 1);
    for (const auto& t : tags) {
        list.push_back(t.toStdString());
    }
    list.push_back(tag.toStdString());
    QStringList out;
    for (const auto& t : model::normalize_service_tags(list)) {
        out.push_back(QString::fromStdString(t));
    }
    return out;
}

QVariantMap LibraryController::serviceDetails(qint64 service_id)
try {
    if (!service_repo_ || service_id < 0) {
        return {};
    }
    const auto svc = service_repo_->get_service(service_id);
    const auto uid = db::RecordUids(*db_).uid_of("services", service_id);
    if (!svc || !uid) {
        return {};
    }
    const QDateTime at = db::service_date(svc->service_at);
    QStringList tags;
    for (const auto& t : svc->tags) {
        tags.push_back(QString::fromStdString(t));
    }
    return {
        {QStringLiteral("uid"), QString::fromStdString(*uid)},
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

qint64 LibraryController::serviceIdFor(const QString& uid)
try {
    return db_ != nullptr ? db::RecordUids(*db_).id_of("services", uid.toStdString()).value_or(0)
                          : 0;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return 0;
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

} // namespace seventhslide::app
