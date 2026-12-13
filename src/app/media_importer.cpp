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
#include <optional>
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

std::optional<MediaImporter::Placed> MediaImporter::place_file(db::MediaKind kind,
                                                               const std::filesystem::path& staged,
                                                               std::string_view extension,
                                                               std::string_view title,
                                                               std::optional<std::int64_t> folder_id)
{
    // The name is opaque and never changes (the registry holds what the
    // library shows), so two files may share a source name, and a name means
    // one file on every computer the library is shared with.
    Placed placed;
    placed.kind = kind;
    placed.filename = QUuid::createUuid().toString(QUuid::Id128).toStdString() + std::string(extension);
    placed.path = media_.library_.media_root() / db::media_subdir(kind) / placed.filename;
    placed.title = std::string(title);
    std::error_code ec;
    std::filesystem::rename(staged, placed.path, ec);
    if (ec) {
        return std::nullopt;
    }
    try {
        media_.media_repo_->upsert_file(kind, placed.filename, placed.title);
        // A folder deleted meanwhile: the file lands loose instead.
        if (folder_id && media_.library_for(kind).folder_browser().contains(*folder_id)) {
            (void)media_.media_repo_->add_folder_item(kind, *folder_id, placed.filename);
        }
    } catch (...) {
        // A file the library does not know about is litter.
        std::filesystem::remove(placed.path, ec);
        throw;
    }
    return placed;
}

void MediaImporter::announce_placed(const std::vector<Placed>& placed, const std::string& owner,
                                    bool note)
{
    if (placed.empty()) {
        return;
    }
    if (note && note_) {
        QStringList titles;
        std::int64_t bytes = 0;
        for (const auto& p : placed) {
            titles.push_back(QString::fromStdString(p.title));
            std::error_code ec;
            const auto size = std::filesystem::file_size(p.path, ec);
            bytes += ec ? 0 : static_cast<std::int64_t>(size);
        }
        if (const auto said = note_(titles, bytes); !said.isEmpty()) {
            emit media_.errorOccurred(said);
        }
    }
    std::map<db::MediaKind, std::vector<std::string>> by_kind;
    for (const auto& p : placed) {
        by_kind[p.kind].push_back(p.filename);
    }
    for (auto& [kind, names] : by_kind) {
        // Thumbs are the expensive half of an import (decode and scale, three
        // tiers per file), so they go to the warming pool too.
        media_.warmer_.warm(kind, std::move(names), owner);
        if (owner.empty()) {
            media_.refresh_listing(kind, MediaController::Reread::Files);
        }
    }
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
    std::optional<Placed> placed;
    try {
        db::Transaction tx(*media_.library_.database());
        placed = place_file(kind, staged, extension, title,
                            replacing ? std::optional<std::int64_t>{} : folder_id);
        if (!placed) {
            discard();
            error = MediaController::tr("The new file could not be moved into the library.");
            return std::nullopt;
        }
        if (replacing) {
            (void)media_.media_repo_->retarget_file(kind, *replacing, placed->filename);
            media_.media_repo_->remove_file(kind, *replacing);
        }
        tx.commit();
    } catch (const std::exception& ex) {
        // Nothing points at it: the rows were rolled back.
        discard();
        if (placed) {
            std::error_code ec;
            std::filesystem::remove(placed->path, ec);
        }
        error = app::report_entry_error(__func__, ex);
        return std::nullopt;
    }
    if (replacing) {
        // A file still open somewhere (a stack playing it) may refuse to go
        // on some systems; it is out of the library either way.
        (void)util::remove_file(media_dir / db::media_subdir(kind) / *replacing);
        remove_thumbs(media_dir, kind, *replacing);
    }
    // A new file in the library has an import's size note (a synced
    // library's size limit); one replacing another takes its place.
    announce_placed({*placed}, {}, !replacing);
    if (replacing) {
        emit media_.filesReplaced();
    }
    return placed->filename;
}

std::vector<std::string> MediaImporter::adopt_staged_batch(const std::vector<StagedMedia>& files,
                                                          std::vector<std::filesystem::path>& moved)
{
    if (!media_.media_repo_ || media_.library_.media_root().empty()) {
        throw std::runtime_error("No library is open");
    }
    std::vector<std::string> names;
    names.reserve(files.size());
    for (const auto& file : files) {
        auto placed = place_file(file.kind, file.staged, file.extension, file.title, file.folder_id);
        if (!placed) {
            throw std::runtime_error("Could not move a new file into the library");
        }
        moved.push_back(placed->path);
        names.push_back(std::move(placed->filename));
    }
    return names;
}

void MediaImporter::announce_adopted(const std::vector<StagedMedia>& files,
                                     const std::vector<std::string>& filenames)
{
    const auto media_dir = media_.library_.media_root();
    std::vector<Placed> placed;
    for (std::size_t i = 0; i < files.size() && i < filenames.size(); ++i) {
        placed.push_back({files[i].kind, media_dir / db::media_subdir(files[i].kind) / filenames[i],
                          filenames[i], files[i].title});
    }
    announce_placed(placed);
}

ImportBatch MediaImporter::batch_for(db::MediaKind kind, std::filesystem::path dir,
                                     const QStringList& local_paths)
{
    ImportBatch batch;
    batch.id = ++last_id_;
    batch.dir = std::move(dir);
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
    return batch;
}

qint64 MediaImporter::import_files(db::MediaKind kind,
                                   const QStringList& local_paths,
                                   qint64 folder_id)
{
    const auto media_dir = media_.library_.media_root();
    if (!media_.media_repo_ || media_dir.empty()) {
        return refuse(refusal::no_library());
    }
    ImportTarget target;
    target.kind = kind;
    if (folder_id > 0) {
        target.folder_id = folder_id;
    }
    auto batch = batch_for(kind, media_dir / db::media_subdir(kind), local_paths);
    const qint64 id = batch.id;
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
    auto dir = freeform::own_media_dir(media_dir, owner);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto batch = batch_for(kind, std::move(dir), local_paths);
    const qint64 id = batch.id;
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
        std::vector<Placed> placed;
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
            placed.push_back({kind, dest, own.name, file.display});
        }
        announce_placed(placed, owner);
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
        // The files are in place and registered. Only what follows them (the
        // size note, the listing) failed.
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
    std::vector<Placed> placed;
    // Until the rows are committed, a failure takes every file of the batch
    // back off the disk: a file the library does not know about is litter.
    try {
        // Begun at the first file to place: a batch with none touches no
        // library.
        std::optional<db::Transaction> tx;
        for (auto& file : batch.files) {
            if (!file.error.empty()) {
                errors.push_back(file_error(file, file.error));
                continue;
            }
            if (!tx) {
                tx.emplace(*media_.library_.database());
            }
            auto one = place_file(target.kind, file.staged, file.source.extension().string(),
                                  file.display, target.folder_id);
            if (!one) {
                errors.push_back(file_error(file, import_not_copied()));
                continue;
            }
            file.staged.clear();
            placed.push_back(std::move(*one));
        }
        if (tx) {
            tx->commit();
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
    QStringList filenames;
    for (const auto& p : placed) {
        filenames.push_back(QString::fromStdString(p.filename));
    }
    announce_placed(placed);
    return filenames;
}

}  // namespace seventhslide::app
