// The media library: images, videos and audio.
//
// Owns the media repository, the folder trees, the browser models and the thumbnail
// cache (see media_controller.hpp for what it borrows).

#include "media_controller.hpp"
#include "media_importer.hpp"
#include "media_library.hpp"


#include "entry_error.hpp"
#include "refusals.hpp"

#include "qvariant_json.hpp"
#include "local_file_path.hpp"
#include "media_thumb_cache.hpp"
#include "media_thumb_warmer.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_listing.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/platform/paths.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <QCoreApplication>
#include <QMetaObject>
#include <QSettings>
#include <QThread>
#include <QUrl>
#include <QVariant>

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

// Icons or list follows the machine, not the library: it is how this
// operator likes to browse on this screen, so it is the one preference kept
// in QSettings. Everything else is stored per library, in its database.
const QString k_view_mode_setting = QStringLiteral("mediaBrowser/viewMode");

/// ``icons`` stays ``icons``; anything else (including unset) is ``list``.
[[nodiscard]] QString normalized_view_mode(const QString& mode)
{
    return mode.trimmed().toLower() == QLatin1String("icons") ? QStringLiteral("icons")
                                                              : QStringLiteral("list");
}

}  // namespace

void MediaController::refresh()
{
    for (auto& generation : files_generation_) {
        ++generation;
    }
    emit audioFileFadesChanged();
    if (media_repo_) {
        image_model_.set_images(media_repo_->list_files(db::MediaKind::Image, true));
        rebuild_media_browsers();
    } else {
        image_model_.set_images({});
        for (auto* lib : libraries_) {
            lib->browser()->set_entries({});
        }
        emit changed();
    }
}

void MediaController::refresh(db::MediaKind kind)
{
    refresh_listing(kind, Reread::Files);
}

void MediaController::on_library_switched()
{
    ++library_revision_;
    warmer_.forget_all();
    forget_file_status();
    set_arrivals({});
}

void MediaController::files_arrived(db::MediaKind kind, const std::vector<std::string>& names)
{
    // Warmed again: a warmer that found the file missing made nothing, and a
    // video's row has no picture until it has.
    // Here now: a look under way from before it came is not told.
    const auto subdir = std::string(db::media_subdir(kind)) + "/";
    const auto k = db::media_index(kind);
    std::vector<std::string> paths;
    paths.reserve(names.size());
    for (const auto& name : names) {
        warmer_.forget(name);
        paths.push_back(subdir + name);
        probing_[k].erase(name);
        auto& status = file_status_[k][name];
        status.present = true;
        status.generation = files_generation_[k];
    }
    arrivals_.arrived(paths);
    ++files_revision_;
    refresh_listing(kind, Reread::FoldersOnly);
    emit filesArrived();
}

std::map<std::string, nlohmann::json, std::less<>> MediaController::audio_file_fades() const
{
    return media_repo_ ? media_repo_->audio_fades_by_file()
                       : std::map<std::string, nlohmann::json, std::less<>>{};
}

void MediaController::refresh_listing(db::MediaKind kind, Reread what)
{
    if (kind == db::MediaKind::Audio && what == Reread::Files) {
        emit audioFileFadesChanged();
    }
    if (what == Reread::Files && media_repo_ && kind == db::MediaKind::Image) {
        image_model_.set_images(media_repo_->list_files(db::MediaKind::Image, true));
    }
    if (what == Reread::Files) {
        ++files_generation_[db::media_index(kind)];
    }
    rebuild_media_browser(kind);
    emit changed();
}

void MediaController::cancel_thumb_warmers()
{
    warmer_.cancel();
}

void MediaController::attach(db::Database& db)
{
    // An import belongs to the library it was started in.
    importer_.cancel_all();
    media_repo_ = std::make_unique<db::MediaRepository>(db);
    forget_file_status();
    for (const auto kind : db::k_media_kinds) {
        library_for(kind).folder_browser().attach(media_repo_->folders(kind));
    }
}

void MediaController::detach()
{
    // Their files are meant for this library and its database.
    importer_.cancel_all();
    media_repo_.reset();
    forget_file_status();
    emit audioFileFadesChanged();
    image_model_.set_images({});
    for (auto* lib : libraries_) {
        lib->folder_browser().detach();
        lib->browser()->set_entries({});
    }
    emit changed();
}

MediaController::MediaController(OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
    , image_model_(this)
    , media_view_mode_(normalized_view_mode(QSettings().value(k_view_mode_setting).toString()))
{
    // Parented, so QML never takes ownership of one it is handed. What a
    // library says goes out as the controller's, and the controller's
    // ``changed`` reaches every library's ``folderId``.
    for (const auto kind : db::k_media_kinds) {
        auto* lib = new MediaLibrary(*this, kind, this);
        libraries_[db::media_index(kind)] = lib;
        connect(lib, &FolderLibrary::errorOccurred, this, &MediaController::errorOccurred);
        connect(this, &MediaController::changed, lib, &FolderLibrary::changed);
    }
    probe_pool_.setMaxThreadCount(1);
    connect(&arrivals_, &MediaArrivals::changed, this, &MediaController::arrivalsChanged);
    connect(&warmer_, &MediaThumbWarmer::videoThumbsMade, this,
            &MediaController::video_thumbs_made_for);
    connect(&warmer_, &MediaThumbWarmer::ownThumbsMade, this, [this] {
        // A Freeform's own video: no listing shows it, the editor does.
        ++files_revision_;
        emit filesArrived();
    });
}

MediaLibrary* MediaController::library(MediaKindQml::Kind kind)
{
    const auto mk = MediaKindQml::to_db(kind);
    return mk ? &library_for(*mk) : nullptr;
}

MediaBrowserModel* MediaController::browser(db::MediaKind kind) noexcept
{
    return library_for(kind).browser();
}

qint64 MediaController::folder_id(db::MediaKind kind) const noexcept
{
    return library_for(kind).folderId();
}

MediaController::~MediaController()
{
    warmer_.cancel();
    probe_pool_.waitForDone();
}

void MediaController::remove_library_files(db::MediaKind kind,
                                           const std::vector<std::string>& filenames)
{
    delete_unlisted_files(kind, unlist_library_files(kind, filenames));
}

std::vector<std::string> MediaController::unlist_library_files(
    db::MediaKind kind, const std::vector<std::string>& filenames)
{
    if (!media_repo_ || filenames.empty()) {
        return {};
    }
    std::vector<std::string> names;
    names.reserve(filenames.size());
    for (const auto& raw : filenames) {
        if (auto fn = util::leaf_filename(raw); !fn.empty()) {
            names.push_back(std::move(fn));
        }
    }
    if (names.empty()) {
        return {};
    }
    // One pass over the stored services and Freeforms for the whole selection.
    // Only images are kept for what still shows them; a kind that refuses
    // instead was checked by the caller.
    const auto shown = db::hidden_when_in_use(kind) ? media_repo_->referenced_images(names)
                                                    : std::unordered_set<std::string>{};

    // One still shown by a service or a Freeform is hidden from the library,
    // its file (and the operator's display name) kept.
    return media_repo_->unlist_files(kind, names, shown);
}

void MediaController::delete_unlisted_files(db::MediaKind kind,
                                            const std::vector<std::string>& removed)
{
    const auto media_dir = library_.media_root();
    if (media_dir.empty() || removed.empty()) {
        return;
    }
    const auto k = db::media_index(kind);
    const auto dir = media_dir / db::media_subdir(kind);
    for (const auto& fn : removed) {
        file_status_[k].erase(fn);
        probing_[k].erase(fn);
        // Windows will not remove a file something has open (the thumbnailer
        // reading one just added, a virus scanner); remove_file waits for it
        // a moment. One that stays is out of the library, but on the disk.
        if (!util::remove_file(dir / fn)) {
            qWarning("SeventhSlide: could not remove %s; it is still in the media folder",
                     (dir / fn).string().c_str());
        }
        remove_thumbs(media_dir, kind, fn);
    }
    emit filesRemoved();
}

QString MediaController::delete_media_file(db::MediaKind kind, const QString& filename)
{
    return delete_media(kind, {filename.toStdString()}, {});
}

QString MediaController::delete_media(db::MediaKind kind, const std::vector<std::string>& filenames,
                                      const std::vector<std::int64_t>& folder_ids)
{
    if (!media_repo_) {
        return refusal::no_library();
    }
    std::vector<std::string> files;
    files.reserve(filenames.size());
    // Each file's refusal in turn, as deleting them one by one would meet them.
    for (const auto& raw : filenames) {
        auto fn = util::leaf_filename(raw);
        if (fn.empty()) {
            return refusal::media_file_gone();
        }
        if (auto why = in_service_refusal(kind, {fn}, false); !why.isEmpty()) {
            return why;
        }
        files.push_back(std::move(fn));
    }
    // The folders and the files' rows go together or not at all: a refusal,
    // or a write that fails part-way, leaves every one as it was.
    std::vector<std::string> removed;
    {
        db::Transaction tx(*library_.database());
        std::vector<std::string> released;
        std::unordered_set<std::string> chosen;
        for (const auto& fn : files) {
            if (chosen.insert(fn).second) {
                released.push_back(fn);
            }
        }
        if (!folder_ids.empty()) {
            std::vector<std::string> in_trees;
            for (const auto folder_id : folder_ids) {
                const auto in_tree = media_repo_->delete_folder_tree(kind, folder_id);
                if (auto why = in_service_refusal(kind, in_tree, true); !why.isEmpty()) {
                    return why;
                }
                in_trees.insert(in_trees.end(), in_tree.begin(), in_tree.end());
            }
            // Same rules as deleting the files one by one. A file still filed
            // in a folder outside the deleted trees is left alone.
            const auto still_linked = media_repo_->list_linked_filenames(kind);
            for (auto& fn : in_trees) {
                if (!still_linked.contains(fn) && chosen.insert(fn).second) {
                    released.push_back(std::move(fn));
                }
            }
        }
        removed = unlist_library_files(kind, released);
        tx.commit();
    }
    // Off the disk only once the rows are committed.
    delete_unlisted_files(kind, removed);
    refresh_listing(kind, Reread::Files);
    return {};
}

QString MediaController::in_service_refusal(db::MediaKind kind,
                                            const std::vector<std::string>& filenames,
                                            bool in_folder)
{
    // An image in use is hidden instead (remove_library_files).
    if (db::hidden_when_in_use(kind) || filenames.empty()) {
        return {};
    }
    // Only videos and audio files get this far: one that is not a video is
    // an audio file.
    const bool video = kind == db::MediaKind::Video;
    if (in_folder) {
        const auto in_use =
            static_cast<int>(media_repo_->referenced_playback_files(kind, filenames).size());
        if (in_use == 0) {
            return {};
        }
        return video ? tr("%n video(s) in this folder are used by service items; remove them "
                          "from those services first.",
                          nullptr, in_use)
                     : tr("%n audio file(s) in this folder are used by service items; remove "
                          "them from those services first.",
                          nullptr, in_use);
    }
    for (const auto& fn : filenames) {
        const int refs = media_repo_->count_playback_refs(kind, fn);
        if (refs > 0) {
            return video ? tr("This video is used by %n service item(s); remove it from those "
                              "services first.",
                              nullptr, refs)
                         : tr("This audio file is used by %n service item(s); remove it from "
                              "those services first.",
                              nullptr, refs);
        }
    }
    return {};
}

nlohmann::json MediaController::item_data(db::MediaKind kind,
                                          const std::string& filename,
                                          bool loop) const
{
    const auto title = title_of(kind, filename);
    return kind == db::MediaKind::Image ? model::image_item_data(filename, title)
                                        : model::playback_item_data(filename, title, loop);
}

std::string MediaController::title_of(db::MediaKind kind, const std::string& filename) const
{
    const auto file = media_repo_ ? media_repo_->get_file(kind, filename) : std::nullopt;
    return file ? file->title() : filename;
}

std::vector<nlohmann::json> MediaController::folder_items_data(db::MediaKind kind,
                                                               std::int64_t folder_id) const
{
    std::vector<nlohmann::json> items;
    if (!media_repo_ || folder_id < 0) {
        return items;
    }
    for (const auto& item : media_repo_->list_folder_items(kind, folder_id)) {
        if (!item.filename.empty()) {
            items.push_back(item_data(kind, item.filename));
        }
    }
    return items;
}

std::optional<nlohmann::json> MediaController::image_folder_data(std::int64_t folder_id) const
{
    if (!media_repo_ || folder_id < 0) {
        return std::nullopt;
    }
    const auto folder = media_repo_->folders(db::MediaKind::Image).get(folder_id);
    if (!folder) {
        return std::nullopt;
    }
    nlohmann::json images = nlohmann::json::array();
    for (const auto& item : media_repo_->list_folder_items(db::MediaKind::Image, folder_id)) {
        if (!item.filename.empty()) {
            images.push_back(item.filename);
        }
    }
    return nlohmann::json{
        {"folder_id", folder_id},
        {"folder_name", folder->name.empty() ? "Image folder" : folder->name},
        {"images", std::move(images)},
    };
}

std::optional<MediaController::MediaPlace> MediaController::place_of(db::MediaKind kind,
                                                                     const std::string& ref) const
{
    if (ref.empty()) {
        return std::nullopt;
    }
    MediaPlace place;
    if (auto own = freeform::own_media_of(ref)) {
        place.path = freeform::own_media_path(library_.media_root(), *own);
        place.sync_path = std::string(model::k_freeform_media_subdir) + "/" + own->place();
        place.leaf = own->name;
        place.own = std::move(own);
        return place;
    }
    place.leaf = util::leaf_filename(ref);
    if (place.leaf.empty()) {
        return std::nullopt;
    }
    place.path = library_.media_root() / db::media_subdir(kind) / place.leaf;
    place.sync_path = std::string(db::media_subdir(kind)) + "/" + place.leaf;
    return place;
}

QString MediaController::file_url_for_media(db::MediaKind kind, const std::string& filename) const
{
    if (filename.empty() || library_.media_root().empty()) {
        return {};
    }
    const auto place = place_of(kind, filename);
    std::error_code ec;
    if (!place || !std::filesystem::is_regular_file(place->path, ec)) {
        return {};
    }
    return QUrl::fromLocalFile(QString::fromStdString(place->path.string())).toString();
}

QString MediaController::media_thumb_url_for(db::MediaKind kind, const std::string& filename) const
{
    if (!has_thumbs(kind) || filename.empty() || library_.media_root().empty()) {
        return {};
    }
    const auto place = place_of(kind, filename);
    if (!place) {
        return {};
    }
    // A missing file gets no URL, so its row shows the glyph. One stat per
    // row: whether the file stays inside the media folder is the provider's
    // check, made when a thumbnail is actually loaded.
    std::error_code ec;
    if (!std::filesystem::is_regular_file(place->path, ec)) {
        return {};
    }
    // An image is read on demand; a video's frame only once the warming pool
    // has made it (and the listing is rebuilt then).
    if (kind == db::MediaKind::Video && !video_thumbs_made(library_.media_root(), place->leaf)) {
        return {};
    }
    // A Freeform's own file goes by its URL, which says whose it is.
    return thumb_url(kind, place->own ? filename : place->leaf);
}

QString MediaController::thumb_url(db::MediaKind kind, const std::string& id) const
{
    // ``v`` busts both the QML pixmap cache and the provider LRU when the active
    // library changes - two libraries can hold different files under one name.
    return QStringLiteral("image://mediathumb/%1/%2?v=%3")
        .arg(QString::fromUtf8(db::media_subdir(kind)),
             QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(id))))
        .arg(library_revision_);
}

QString MediaController::listed_thumb_url(db::MediaKind kind, const std::string& filename) const
{
    if (library_.media_root().empty()) {
        return {};
    }
    const auto& known = file_status_[db::media_index(kind)];
    const auto it = known.find(filename);
    // A missing file gets no URL, so its row shows the glyph; a video's
    // frame only once the warming pool has made it.
    if (it == known.end() || !it->second.present
        || (kind == db::MediaKind::Video && !it->second.thumbs_ready)) {
        return {};
    }
    return thumb_url(kind, filename);
}

void MediaController::probe_files(db::MediaKind kind, std::vector<std::string> names)
{
    const auto media_dir = library_.media_root();
    if (names.empty() || media_dir.empty()) {
        return;
    }
    const auto k = db::media_index(kind);
    const Probe probe{++probe_serial_, files_generation_[k]};
    for (const auto& name : names) {
        probing_[k][name] = probe;
    }
    using Found = std::vector<std::pair<std::string, FileStatus>>;
    run_off_gui(
        this, probe_pool_,
        [media_dir, kind, names = std::move(names)] {
            SEVENTHSLIDE_EXPECT_OFF_GUI("Looking at media files");
            const auto dir = media_dir / db::media_subdir(kind);
            Found found;
            found.reserve(names.size());
            for (const auto& name : names) {
                std::error_code ec;
                FileStatus status;
                status.present = std::filesystem::is_regular_file(dir / name, ec);
                status.thumbs_ready = kind == db::MediaKind::Video && status.present
                                      && video_thumbs_made(media_dir, name);
                found.emplace_back(name, status);
            }
            return found;
        },
        [this, kind, k, serial = probe.serial, generation = probe.generation](OffGui<Found> told) {
            auto& probing = probing_[k];
            if (!told.value) {
                // Asked again by the next rebuild.
                std::erase_if(probing,
                              [serial](const auto& p) { return p.second.serial == serial; });
                (void)told.error_text("probe_files");
                return;
            }
            const auto shows = [kind](const FileStatus& s) {
                return s.present && (kind != db::MediaKind::Video || s.thumbs_ready);
            };
            auto& known = file_status_[k];
            bool moved = false;
            for (const auto& [name, status] : *told.value) {
                const auto p = probing.find(name);
                if (p == probing.end() || p->second.serial != serial) {
                    continue;  // forgotten, arrived or looked at again since
                }
                probing.erase(p);
                const auto [it, added] = known.try_emplace(name);
                const bool showed = !added && shows(it->second);
                // Thumbs the warming pool made meanwhile stay made.
                const bool thumbs = status.thumbs_ready
                                    || (!added && it->second.thumbs_ready && status.present);
                it->second = {status.present, thumbs, generation};
                moved = moved || shows(it->second) != showed;
            }
            if (moved) {
                refresh_listing(kind, Reread::FoldersOnly);
            }
        });
}

void MediaController::forget_file_status()
{
    for (auto& known : file_status_) {
        known.clear();
    }
    for (auto& probing : probing_) {
        probing.clear();
    }
}

void MediaController::rebuild_media_browsers()
{
    for (const auto kind : db::k_media_kinds) {
        rebuild_media_browser(kind);
    }
    emit changed();
}

void MediaController::rebuild_media_browser(db::MediaKind kind)
{
    library_for(kind).rebuild_browser();
}

FolderLibrary::FileRows MediaController::media_file_rows(db::MediaKind kind)
{
    const auto& browser = library_for(kind).folder_browser();
    // Sound has no thumbnails; its tiles show a glyph.
    const bool thumbs = has_thumbs(kind);
    const auto listing =
        db::list_media(*media_repo_, kind, browser.folder(), browser.query().toStdString());

    std::vector<MediaBrowserEntry> entries;
    entries.reserve(listing.files.size());

    std::vector<std::string> warm_filenames;
    // What is not known since the registry was last read is looked at, its
    // row keeping what was known before meanwhile.
    const auto k = db::media_index(kind);
    const auto generation = files_generation_[k];
    std::vector<std::string> probe;
    for (const auto& file : listing.files) {
        MediaBrowserEntry e;
        e.kind = MediaBrowserEntry::Kind::File;
        e.id = file.item_id;
        e.name = file.title;
        e.filename = file.filename;
        if (thumbs) {
            e.thumb_url = listed_thumb_url(kind, file.filename).toStdString();
            const auto known = file_status_[k].find(file.filename);
            const auto looking = probing_[k].find(file.filename);
            if ((known == file_status_[k].end() || known->second.generation != generation)
                && (looking == probing_[k].end() || looking->second.generation != generation)) {
                probe.push_back(file.filename);
            }
            if (warmer_.queue_first(file.filename)) {
                warm_filenames.push_back(file.filename);
            }
        }
        entries.push_back(std::move(e));
    }
    if (!thumbs) {
        return {.rows = std::move(entries), .then = {}};
    }
    return {.rows = std::move(entries),
            .then = [this, kind, unknown = std::move(probe),
                     warm = std::move(warm_filenames)]() mutable {
                probe_files(kind, std::move(unknown));
                warmer_.warm(kind, std::move(warm));
            }};
}

void MediaController::video_thumbs_made_for(const std::vector<std::string>& filenames)
{
    const auto k = db::media_index(db::MediaKind::Video);
    auto& known = file_status_[k];
    bool moved = false;
    for (const auto& name : filenames) {
        auto& status = known[name];
        if (!status.present || !status.thumbs_ready) {
            status = {true, true, files_generation_[k]};
            moved = true;
        }
    }
    if (moved) {
        refresh_listing(db::MediaKind::Video, Reread::FoldersOnly);
    }
}

void MediaController::setMediaViewMode(const QString& mode)
{
    const auto next = normalized_view_mode(mode);
    if (media_view_mode_ == next) {
        return;
    }
    media_view_mode_ = next;
    QSettings settings;
    settings.setValue(k_view_mode_setting, media_view_mode_);
    emit viewModeChanged();
}

QVariantMap MediaController::renameMediaFile(MediaKindQml::Kind kind,
                                             const QString& filename,
                                             const QString& new_stem)
try {
    QVariantMap out;
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        out.insert(QStringLiteral("error"), refusal::unknown_media_kind());
        return out;
    }
    if (!media_repo_) {
        out.insert(QStringLiteral("error"), refusal::no_library());
        return out;
    }
    const auto old_fn = util::leaf_filename(filename.toStdString());
    if (old_fn.empty()) {
        out.insert(QStringLiteral("error"), refusal::media_file_gone());
        return out;
    }

    auto stem = new_stem.trimmed();
    stem.replace(QLatin1Char('/'), QString());
    stem.replace(QLatin1Char('\\'), QString());
    // Drop a trailing extension if the user typed one - we keep the original.
    {
        const auto as_path = std::filesystem::path(stem.toStdString());
        if (db::is_any_media_filename(as_path.filename().string())) {
            stem = QString::fromStdString(as_path.stem().string());
        }
    }
    stem = stem.trimmed();
    if (stem.isEmpty() || stem == QLatin1String(".") || stem == QLatin1String("..")) {
        out.insert(QStringLiteral("error"), refusal::name_required());
        return out;
    }

    auto file = media_repo_->get_file(*mk, old_fn);
    if (!file) {
        out.insert(QStringLiteral("error"), refusal::media_file_gone());
        return out;
    }
    // The title keeps its extension; the file keeps its name.
    auto ext = std::filesystem::path(file->title()).extension().string();
    if (ext.empty()) {
        ext = std::filesystem::path(file->filename).extension().string();
    }
    media_repo_->set_display_name(*mk, old_fn, stem.toStdString() + ext);
    refresh_listing(*mk, Reread::Files);
    out.insert(QStringLiteral("filename"), QString::fromStdString(old_fn));
    return out;
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), app::report_entry_error(__func__, ex)}};
}

QVariantMap MediaController::audioFileFades(const QString& filename)
try {
    if (!media_repo_) {
        return {};
    }
    return to_qvariant(media_repo_->audio_fades(util::leaf_filename(filename.toStdString())))
        .toMap();
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QString MediaController::setAudioFileFades(const QString& filename, const QVariantMap& fades)
try {
    if (!media_repo_) {
        return refusal::no_library();
    }
    const auto fn = util::leaf_filename(filename.toStdString());
    if (fn.empty() || !media_repo_->get_file(db::MediaKind::Audio, fn)) {
        return refusal::media_file_gone();
    }
    const nlohmann::json given = to_json(QVariant(fades));
    media_repo_->set_audio_fades(fn, given);
    emit audioFileFadesChanged();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString MediaController::mediaFileUrl(MediaKindQml::Kind kind, const QString& filename,
                                      int /*revision*/) const
{
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        return {};
    }
    return file_url_for_media(*mk, filename.toStdString());
}

QString MediaController::mediaThumbUrl(MediaKindQml::Kind kind, const QString& filename,
                                       int /*revision*/)
{
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        return {};
    }
    const auto ref = filename.toStdString();
    auto url = media_thumb_url_for(*mk, ref);
    // A Freeform's own video has its frame made the first time it is shown:
    // no listing warms it. The URL follows once it is there.
    if (url.isEmpty() && *mk == db::MediaKind::Video) {
        if (const auto place = place_of(*mk, ref); place && place->own) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(place->path, ec)
                && warmer_.queue_first(place->leaf)) {
                warmer_.warm(*mk, {place->leaf}, place->own->owner);
            }
        }
    }
    return url;
}

QString MediaController::arrivingDeleteNote(MediaKindQml::Kind kind, const QStringList& filenames,
                                            const QVariantList& folder_ids) const
try {
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk || arrivals_.empty()) {
        return {};
    }
    std::set<std::string> names;
    for (const auto& filename : filenames) {
        names.insert(util::leaf_filename(filename.toStdString()));
    }
    if (media_repo_) {
        for (const auto& id : folder_ids) {
            for (auto& fn : media_repo_->list_folder_tree_filenames(*mk, id.toLongLong())) {
                names.insert(std::move(fn));
            }
        }
    }
    const auto subdir = std::string(db::media_subdir(*mk)) + "/";
    const auto coming = std::ranges::count_if(names, [&](const std::string& fn) {
        return !fn.empty() && on_its_way(subdir + fn);
    });
    if (coming == 0) {
        return {};
    }
    // Shown only for what is still coming: a delete goes to every computer
    // whatever is selected, but what looks broken here is what is deleted in
    // haste.
    if (filenames.size() == 1 && folder_ids.isEmpty()) {
        return tr("It is still on its way to this computer. Deleting it deletes it on every "
                  "computer that shares the library, those that have it too.");
    }
    if (coming == 1) {
        return tr("One of them is still on its way to this computer. Deleting deletes it on "
                  "every computer that shares the library, those that have it too.");
    }
    return tr("%1 of them are still on their way to this computer. Deleting deletes them on "
              "every computer that shares the library, those that have them too.")
        .arg(coming);
} catch (const std::exception& ex) {
    // Only a note: the confirm still asks without it.
    qWarning("SeventhSlide: could not tell which files are coming: %s", ex.what());
    return {};
}

QVariantMap MediaController::arrival(MediaKindQml::Kind kind, const QString& filename,
                                     int /*revision*/) const
{
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk || arrivals_.empty()) {
        return {};
    }
    const auto place = place_of(*mk, filename.toStdString());
    return place ? arrival_at(place->sync_path) : QVariantMap{};
}

std::filesystem::path MediaController::resolve_media_path(const QString& subdir,
                                                      const QString& filename) const
{
    const auto sub = subdir.trimmed().toLower().toStdString();
    // A Freeform's own file whole (its URL says where it is); anything else
    // by its leaf.
    auto fn = filename.toStdString();
    if (!freeform::own_media_of(fn)) {
        fn = util::leaf_filename(fn);
    }
    return library_.resolve_media_path(sub, fn);
}

QString MediaController::mediaFilePatterns(MediaKindQml::Kind kind) const
{
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        return {};
    }
    QStringList patterns;
    for (const auto ext : db::media_extensions(*mk)) {
        patterns.push_back(QStringLiteral("*") + QString::fromUtf8(ext));
    }
    return patterns.join(QLatin1Char(' '));
}

QString MediaController::mediaFileDisplayName(MediaKindQml::Kind kind, const QString& filename)
try {
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        return {};
    }
    if (const auto own = freeform::own_media_of(filename.toStdString())) {
        // Not the library's: called what it was brought in as.
        return QString::fromStdString(freeform::own_media_title(own->name));
    }
    const auto fn = util::leaf_filename(filename.toStdString());
    if (fn.empty()) {
        return {};
    }
    return QString::fromStdString(title_of(*mk, fn));
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return filename;
}

qint64 MediaController::importMedia(MediaKindQml::Kind kind,
                                    const QStringList& local_paths,
                                    qint64 folder_id)
{
    const auto mk = MediaKindQml::to_db(kind);
    if (!mk) {
        return importer_.refuse(refusal::unknown_media_kind());
    }
    return import_files(*mk, local_paths, folder_id);
}

qint64 MediaController::import_files(db::MediaKind kind, const QStringList& local_paths,
                                     qint64 folder_id)
{
    return importer_.import_files(kind, local_paths, folder_id);
}

void MediaController::refresh_folders(db::MediaKind kind)
{
    refresh_listing(kind, Reread::FoldersOnly);
}

void MediaController::own_media_arrived()
{
    // Nothing lists them; what shows them looks again.
    ++files_revision_;
    emit filesArrived();
}

}  // namespace seventhslide::app
