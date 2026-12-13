// How files come into the media library (media_importer.hpp).

#include "media_importer.hpp"

#include "entry_error.hpp"
#include "local_file_path.hpp"
#include "media_controller.hpp"
#include "media_thumb_cache.hpp"
#include "refusals.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <QMetaObject>
#include <QUuid>
#include <QVariantMap>

#include <map>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

/// Why a file imported as ``kind`` was not, as its error says it after its
/// name ("notes.txt: ..."), as file_importer.hpp's reasons are. Each kind's
/// words are whole, for a translation to word as its language does.
[[nodiscard]] QString not_a_kind_of(db::MediaKind kind)
{
    switch (kind) {
    case db::MediaKind::Image:
        return MediaController::tr("not a picture SeventhSlide can use");
    case db::MediaKind::Video:
        return MediaController::tr("not a video SeventhSlide can use");
    case db::MediaKind::Audio:
        return MediaController::tr("not an audio file SeventhSlide can use");
    }
    return MediaController::tr("not a file SeventhSlide can use");
}

[[nodiscard]] QVariantMap import_result(const QStringList& errors, const QStringList& filenames)
{
    QVariantMap out;
    out.insert(QStringLiteral("ok"), errors.isEmpty());
    out.insert(QStringLiteral("count"), static_cast<int>(filenames.size()));
    out.insert(QStringLiteral("errors"), errors);
    out.insert(QStringLiteral("filenames"), filenames);
    return out;
}

[[nodiscard]] QString file_error(const ImportFile& file, const std::string& why)
{
    return QString::fromStdString(file.display) + QStringLiteral(": ")
           + QString::fromStdString(why);
}

}  // namespace

MediaImporter::MediaImporter(MediaController& media)
    : media_(media)
    , files_([&media] { emit media.importProgressChanged(); })
{
}

qint64 MediaImporter::refuse(const QString& why)
{
    // Reported like any other import, once the caller holds the id.
    const qint64 id = ++last_id_;
    QMetaObject::invokeMethod(
        &media_,
        [&media = media_, id, why] { emit media.importFinished(id, import_result({why}, {})); },
        Qt::QueuedConnection);
    return id;
}

std::optional<std::string> MediaImporter::adopt_staged(
    db::MediaKind kind,
    const std::filesystem::path& staged,
    std::string_view extension,
    std::string_view title,
    std::optional<std::int64_t> folder_id,
    const std::optional<std::string>& replacing,
    QString& error)
{
    const auto discard = [&staged] {
        std::error_code ec;
        std::filesystem::remove(staged, ec);
    };
    const auto media_dir = media_.library_.media_root();
    if (!media_.media_repo_ || media_dir.empty()) {
        discard();
        error = refusal::no_library();
        return std::nullopt;
    }
    const auto dir = media_dir / db::media_subdir(kind);
    // Opaque and never changing, as an import's name is.
    const std::string filename =
        QUuid::createUuid().toString(QUuid::Id128).toStdString() + std::string(extension);
    const auto dest = dir / filename;
    std::error_code ec;
    std::filesystem::rename(staged, dest, ec);
    if (ec) {
        discard();
        error = MediaController::tr("The new file could not be moved into the library.");
        return std::nullopt;
    }
    try {
        db::Transaction tx(*media_.library_.database());
        media_.media_repo_->upsert_file(kind, filename, title);
        if (replacing) {
            (void)media_.media_repo_->retarget_file(kind, *replacing, filename);
            media_.media_repo_->remove_file(kind, *replacing);
        } else if (folder_id && media_.library_for(kind).folder_browser().contains(*folder_id)) {
            (void)media_.media_repo_->add_folder_item(kind, *folder_id, filename);
        }
        tx.commit();
    } catch (const std::exception& ex) {
        // Nothing points at it: the rows were rolled back.
        std::filesystem::remove(dest, ec);
        error = app::report_entry_error(__func__, ex);
        return std::nullopt;
    }
    if (replacing) {
        // A file still open somewhere (a stack playing it) may refuse to go
        // on some systems; it is out of the library either way.
        (void)util::remove_file(dir / *replacing);
        remove_thumbs(media_dir, kind, *replacing);
    }
    if (!replacing && note_) {
        // A new file in the library, as an import's (a synced library's size
        // limit); one replacing another takes its place.
        const auto size = std::filesystem::file_size(dest, ec);
        if (const auto note = note_({QString::fromUtf8(title)},
                                           ec ? 0 : static_cast<std::int64_t>(size));
            !note.isEmpty()) {
            emit media_.errorOccurred(note);
        }
    }
    media_.warmer_.warm(kind, {filename});
    media_.refresh_listing(kind, MediaController::Reread::Files);
    if (replacing) {
        emit media_.filesReplaced();
    }
    return filename;
}

std::vector<std::string> MediaImporter::adopt_staged_batch(const std::vector<StagedMedia>& files,
                                                            std::vector<std::filesystem::path>& moved)
{
    const auto media_dir = media_.library_.media_root();
    if (!media_.media_repo_ || media_dir.empty()) {
        throw std::runtime_error("No library is open");
    }
    std::vector<std::string> names;
    names.reserve(files.size());
    for (const auto& file : files) {
        const std::string filename =
            QUuid::createUuid().toString(QUuid::Id128).toStdString() + file.extension;
        const auto dest = media_dir / db::media_subdir(file.kind) / filename;
        std::error_code ec;
        std::filesystem::rename(file.staged, dest, ec);
        if (ec) {
            throw std::runtime_error("Could not move a new file into the library");
        }
        moved.push_back(dest);
        media_.media_repo_->upsert_file(file.kind, filename, file.title);
        // A folder deleted meanwhile: the file lands loose instead.
        if (file.folder_id && media_.library_for(file.kind).folder_browser().contains(*file.folder_id)) {
            (void)media_.media_repo_->add_folder_item(file.kind, *file.folder_id, filename);
        }
        names.push_back(filename);
    }
    return names;
}

void MediaImporter::announce_adopted(const std::vector<StagedMedia>& files,
                                       const std::vector<std::string>& filenames)
{
    std::set<db::MediaKind> kinds;
    QStringList titles;
    std::int64_t bytes = 0;
    std::map<db::MediaKind, std::vector<std::string>> by_kind;
    for (std::size_t i = 0; i < files.size() && i < filenames.size(); ++i) {
        kinds.insert(files[i].kind);
        titles.push_back(QString::fromStdString(files[i].title));
        std::error_code ec;
        const auto size = std::filesystem::file_size(
            media_.library_.media_root() / db::media_subdir(files[i].kind) / filenames[i], ec);
        bytes += ec ? 0 : static_cast<std::int64_t>(size);
        by_kind[files[i].kind].push_back(filenames[i]);
    }
    for (auto& [kind, names] : by_kind) {
        media_.warmer_.warm(kind, std::move(names));
    }
    for (const auto kind : kinds) {
        media_.refresh_listing(kind, MediaController::Reread::Files);
    }
    if (note_ && !titles.isEmpty()) {
        if (const auto note = note_(titles, bytes); !note.isEmpty()) {
            emit media_.errorOccurred(note);
        }
    }
}

qint64 MediaImporter::import_files(db::MediaKind kind,
                                     const QStringList& local_paths,
                                     qint64 folder_id)
{
    const auto media_dir = media_.library_.media_root();
    if (!media_.media_repo_ || media_dir.empty()) {
        return refuse(refusal::no_library());
    }
    const qint64 id = ++last_id_;

    ImportTarget target;
    target.kind = kind;
    if (folder_id > 0) {
        target.folder_id = folder_id;
    }
    ImportBatch batch;
    batch.id = id;
    batch.dir = media_dir / db::media_subdir(kind);
    batch.max_bytes = db::max_import_bytes(kind);
    batch.files.reserve(static_cast<std::size_t>(local_paths.size()));
    for (const auto& raw : local_paths) {
        ImportFile file;
        file.source = local_path_from_qml(raw);
        file.display = file.source.filename().string();
        if (!db::is_media_filename(kind, file.display)) {
            file.error = not_a_kind_of(kind).toStdString();
        }
        batch.files.push_back(std::move(file));
    }
    files_.start(std::move(batch), [this, target](ImportBatch done) {
        finish_import(target, std::move(done));
    });
    return id;
}

qint64 MediaImporter::import_freeform_media(db::MediaKind kind, const QStringList& local_paths,
                                              const std::string& owner, const std::string& title)
{
    const auto media_dir = media_.library_.media_root();
    if (media_dir.empty() || !media_.media_repo_) {
        return refuse(refusal::no_library());
    }
    if (!freeform::is_own_media_part(owner) || kind == db::MediaKind::Audio) {
        return refuse(refusal::freeform_gone());
    }
    const qint64 id = ++last_id_;
    ImportBatch batch;
    batch.id = id;
    batch.dir = freeform::own_media_dir(media_dir, owner);
    std::error_code ec;
    std::filesystem::create_directories(batch.dir, ec);
    batch.max_bytes = db::max_import_bytes(kind);
    batch.files.reserve(static_cast<std::size_t>(local_paths.size()));
    for (const auto& raw : local_paths) {
        ImportFile file;
        file.source = local_path_from_qml(raw);
        file.display = file.source.filename().string();
        if (!db::is_media_filename(kind, file.display)) {
            file.error = not_a_kind_of(kind).toStdString();
        }
        batch.files.push_back(std::move(file));
    }
    files_.start(std::move(batch), [this, kind, owner, title](ImportBatch done) {
        finish_freeform_import(kind, owner, title, std::move(done));
    });
    return id;
}

void MediaImporter::finish_freeform_import(db::MediaKind kind, const std::string& owner,
                                             const std::string& title, ImportBatch batch) noexcept
{
    QStringList errors;
    QStringList urls;
    try {
        QStringList titles;
        std::int64_t bytes = 0;
        std::vector<std::string> warm;
        for (auto& file : batch.files) {
            if (!file.error.empty()) {
                errors.push_back(file_error(file, file.error));
                continue;
            }
            const freeform::OwnMedia own{
                owner, freeform::new_own_media_name(title.empty() ? file.display : title,
                                                    file.source.extension().string())};
            const auto dest = batch.dir / own.name;
            std::error_code ec;
            std::filesystem::rename(file.staged, dest, ec);
            if (ec) {
                std::filesystem::remove(file.staged, ec);
                errors.push_back(file_error(file, import_not_copied()));
                continue;
            }
            urls.push_back(QString::fromStdString(freeform::own_media_url(own)));
            titles.push_back(QString::fromStdString(file.display));
            const auto size = std::filesystem::file_size(dest, ec);
            bytes += ec ? 0 : static_cast<std::int64_t>(size);
            warm.push_back(own.name);
        }
        if (note_ && !titles.isEmpty()) {
            if (const auto note = note_(titles, bytes); !note.isEmpty()) {
                emit media_.errorOccurred(note);
            }
        }
        media_.warmer_.warm(kind, std::move(warm), owner);
    } catch (const std::exception& ex) {
        errors.push_back(app::report_entry_error(__func__, ex));
    }
    emit media_.importFinished(batch.id, import_result(errors, urls));
}

void MediaImporter::finish_import(const ImportTarget& target, ImportBatch batch) noexcept
{
    QStringList errors;
    QStringList filenames;
    try {
        filenames = commit_import(target, batch, errors);
    } catch (const std::exception& ex) {
        // The files are in place and registered. Only the browser refresh
        // after them failed.
        const auto message = app::report_entry_error(__func__, ex);
        errors.push_back(message);
        emit media_.errorOccurred(message);
    }
    emit media_.importFinished(batch.id, import_result(errors, filenames));
}

QStringList MediaImporter::commit_import(const ImportTarget& target,
                                          ImportBatch& batch,
                                          QStringList& errors)
{
    struct Placed {
        std::filesystem::path path;
        std::string filename;
        const ImportFile* file;
    };
    std::vector<Placed> placed;

    // Until the rows are committed, a failure takes every file of the batch
    // back off the disk: a file the library does not know about is litter.
    try {
        for (auto& file : batch.files) {
            if (!file.error.empty()) {
                errors.push_back(file_error(file, file.error));
                continue;
            }
            // The name is opaque and never changes (the registry holds what
            // the library shows), so two files may share a source name, and a
            // name means one file on every computer the library is shared with.
            const auto filename = QUuid::createUuid().toString(QUuid::Id128).toStdString()
                                  + file.source.extension().string();
            const auto dest = batch.dir / filename;
            std::error_code ec;
            std::filesystem::rename(file.staged, dest, ec);
            if (ec) {
                errors.push_back(file_error(file, import_not_copied()));
                continue;
            }
            file.staged.clear();
            placed.push_back({dest, filename, &file});
        }
        // A folder deleted while the files copied: they land loose instead.
        const std::int64_t folder_id =
            !placed.empty() && target.folder_id && media_.library_for(target.kind).folder_browser().contains(*target.folder_id)
                ? *target.folder_id
                : -1;
        if (!placed.empty()) {
            db::Transaction tx(*media_.library_.database());
            for (const auto& p : placed) {
                media_.media_repo_->upsert_file(target.kind, p.filename, p.file->display);
                if (folder_id >= 0) {
                    (void)media_.media_repo_->add_folder_item(target.kind, folder_id, p.filename);
                }
            }
            tx.commit();
        }
    } catch (const std::exception& ex) {
        for (const auto& p : placed) {
            std::error_code ec;
            std::filesystem::remove(p.path, ec);
        }
        placed.clear();
        errors.push_back(app::report_entry_error(__func__, ex));
    }
    for (const auto& file : batch.files) {
        if (!file.staged.empty()) {
            std::error_code ec;
            std::filesystem::remove(file.staged, ec);
        }
    }
    if (placed.empty()) {
        return {};
    }

    QStringList filenames;
    QStringList titles;
    std::int64_t bytes = 0;
    std::vector<std::string> warm;
    warm.reserve(placed.size());
    for (const auto& p : placed) {
        filenames.push_back(QString::fromStdString(p.filename));
        titles.push_back(QString::fromStdString(p.file->display));
        std::error_code ec;
        const auto size = std::filesystem::file_size(p.path, ec);
        bytes += ec ? 0 : static_cast<std::int64_t>(size);
        warm.push_back(p.filename);
    }
    if (note_) {
        if (const auto note = note_(titles, bytes); !note.isEmpty()) {
            emit media_.errorOccurred(note);
        }
    }
    // Thumbs are the expensive half of an import (decode and scale, three
    // tiers per file), so they go to the warming pool too.
    media_.warmer_.warm(target.kind, std::move(warm));
    media_.refresh_listing(target.kind, MediaController::Reread::Files);
    return filenames;
}

}  // namespace seventhslide::app
