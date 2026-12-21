// A PowerPoint presentation brought in as an image folder; see
// powerpoint_controller.hpp.

#include "powerpoint_controller.hpp"

#include "entry_error.hpp"
#include "media_controller.hpp"
#include "media_importer.hpp"
#include "open_library.hpp"
#include "powerpoint_export.hpp"
#include "refusals.hpp"
#include "tools_controller.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/folder_tree.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/util/unique_name.hpp>

#include <QMetaObject>
#include <QPointer>
#include <QUrl>
#include <QtLogging>

#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

namespace fs = std::filesystem;

/// ``raw`` from QML, a path or a file URL, as a path, read as UTF-16 so a
/// name in any script survives on every system.
fs::path path_from_qml(const QString& raw)
{
    const QString local = raw.startsWith(QStringLiteral("file:")) ? QUrl(raw).toLocalFile() : raw;
    return fs::path(local.toStdU16String());
}

std::string utf8_of(const fs::path& path)
{
    return QString::fromStdU16String(path.u16string()).toStdString();
}

void remove_quietly(const fs::path& path)
{
    std::error_code ec;
    fs::remove_all(path, ec);
}

}  // namespace

PowerPointController::PowerPointController(ToolsController& tools,
                                           OpenLibrary& library,
                                           MediaController& media,
                                           QObject* parent)
    : QObject(parent)
    , tools_(tools)
    , library_(library)
    , media_(media)
    , installed_(powerpoint::installed())
{
    connect(&tools_.jobs(), &ToolJobs::changed, this, [this] {
        if (!imports_.empty()) {
            emit jobsChanged();
        }
    });
}

PowerPointController::~PowerPointController()
{
    for (const auto& import : imports_.entries()) {
        if (import->job_id != 0) {
            tools_.jobs().cancel(import->job_id);
        }
        remove_quietly(import->staging);
    }
}

bool PowerPointController::available() const
{
    return installed_ || export_for_tests_ != nullptr;
}

QStringList PowerPointController::nameFilters()
{
    return {tr("PowerPoint presentations (%1)").arg(powerpoint::file_patterns()), tr("All files (*)")};
}

QVariantList PowerPointController::jobs() const
{
    return imports_.rows(tools_.jobs());
}

double PowerPointController::progress() const
{
    return imports_.progress(tools_.jobs());
}

qint64 PowerPointController::refuse(const QString& why)
{
    const qint64 id = ++last_id_;
    QMetaObject::invokeMethod(
        this,
        [this, id, why] {
            emit importFinished(id, {{QStringLiteral("ok"), false},
                                     {QStringLiteral("error"), why},
                                     {QStringLiteral("folderId"), -1},
                                     {QStringLiteral("parentId"), -1},
                                     {QStringLiteral("count"), 0}});
        },
        Qt::QueuedConnection);
    return id;
}

qint64 PowerPointController::importSlides(const QString& file, qint64 folderId)
{
    if (!available()) {
        return refuse(tr("PowerPoint is not installed on this computer."));
    }
    if (library_.media_root().empty() || media_.media_repo() == nullptr
        || library_.database() == nullptr) {
        return refuse(refusal::no_library());
    }
    if (library_.read_only()) {
        return refuse(refusal::view_only());
    }
    const fs::path source = path_from_qml(file);
    std::error_code ec;
    if (source.empty() || !fs::is_regular_file(source, ec)) {
        return refuse(tr("That presentation is not there any more."));
    }
    auto import = std::make_unique<Import>();
    import->id = ++last_id_;
    import->title = utf8_of(source.filename());
    import->source = source;
    if (folderId > 0) {
        import->parent_folder = folderId;
    }
    import->media_root = library_.media_root();
    // A staging name, as an import's: hidden, listed by nothing, and swept
    // when a library opens after a crash.
    import->staging = library::staging_path(import->media_root / db::media_subdir(db::MediaKind::Image));
    fs::create_directories(import->staging, ec);
    if (ec) {
        return refuse(tr("Could not write to the library’s media folder"));
    }
    auto spec = export_for_tests_ ? export_for_tests_(import->source, import->staging)
                                  : powerpoint::export_job(import->source, import->staging, import->title);
    if (!spec) {
        remove_quietly(import->staging);
        return refuse(tr("PowerPoint is not installed on this computer."));
    }
    spec->progress = powerpoint::progress_of;
    const qint64 id = import->id;
    Import& added = imports_.add(std::move(import));
    added.job_id = tools_.jobs().start(std::move(*spec), [self = QPointer(this), id](const ToolJob& job) {
        if (self) {
            self->on_exported(id, job);
        }
    });
    emit jobsChanged();
    return id;
}

void PowerPointController::on_exported(qint64 id, const ToolJob& job)
{
    Import* import = imports_.find(id);
    if (import == nullptr) {
        return;
    }
    import->job_id = 0;
    if (import->cancelled || job.state == ToolJobState::Cancelled) {
        finish(id, tr("Stopped"));
        return;
    }
    if (job.state != ToolJobState::Done) {
        qWarning("SeventhSlide: PowerPoint export failed: %s", job.error.c_str());
        finish(id, powerpoint::failure_text(job.error));
        return;
    }
    take_in(*import);
}

void PowerPointController::take_in(Import& import)
{
    const qint64 id = import.id;
    if (library_.media_root() != import.media_root || library_.database() == nullptr
        || media_.media_repo() == nullptr) {
        finish(id, tr("Another library was opened before it finished"));
        return;
    }
    // One folder's listing: quick enough for the window's thread.
    const auto pictures = powerpoint::slide_pictures(import.staging);
    if (pictures.empty()) {
        finish(id, tr("PowerPoint made no pictures of the slides."));
        return;
    }
    auto& repo = *media_.media_repo();
    std::vector<MediaImporter::StagedMedia> staged;
    std::vector<fs::path> moved;
    std::vector<std::string> names;
    std::int64_t folder_id = -1;
    try {
        db::Transaction tx(*library_.database());
        auto tree = repo.folders(db::MediaKind::Image);
        // A folder deleted meanwhile: the new one goes at the top.
        auto& parent = import.parent_folder;
        if (parent && !tree.get(*parent)) {
            parent.reset();
        }
        const std::string stem = utf8_of(import.source.stem());
        const std::string name = stem.empty() ? tr("Presentation").toStdString() : stem;
        const auto taken = util::taken_names(tree.children(parent), &model::Folder::name);
        folder_id = tree.create(util::unique_name(name, name, taken), parent);
        for (const auto& picture : pictures) {
            MediaImporter::StagedMedia file;
            file.kind = db::MediaKind::Image;
            file.staged = picture.path;
            file.extension = ".png";
            file.title = tr("Slide %1").arg(picture.number).toStdString() + ".png";
            file.folder_id = folder_id;
            staged.push_back(std::move(file));
        }
        names = media_.importer().adopt_staged_batch(staged, moved);
        tx.commit();
    } catch (const std::exception& ex) {
        for (const auto& path : moved) {
            remove_quietly(path);
        }
        finish(id, report_entry_error("importSlides", ex));
        return;
    }
    // What shows the new folder is read again; the import has happened
    // whatever that says.
    try {
        media_.importer().announce_adopted(staged, names);
        media_.refresh_folders(db::MediaKind::Image);
    } catch (const std::exception& ex) {
        (void)report_entry_error("importSlides refresh", ex);
    }
    finish(id, {}, folder_id, static_cast<int>(names.size()));
}

void PowerPointController::finish(qint64 id, const QString& error, std::int64_t folder_id, int count)
{
    std::unique_ptr<Import> done = imports_.take(id);
    if (!done) {
        return;
    }
    // Whatever PowerPoint left that the library did not take.
    remove_quietly(done->staging);
    emit jobsChanged();
    emit importFinished(id, {{QStringLiteral("ok"), error.isEmpty()},
                             {QStringLiteral("error"), error},
                             {QStringLiteral("folderId"), static_cast<qint64>(folder_id)},
                             {QStringLiteral("parentId"), static_cast<qint64>(done->parent_folder.value_or(-1))},
                             {QStringLiteral("count"), count}});
}

void PowerPointController::cancelImport(qint64 id)
{
    // Its job reports Cancelled, and the import with it.
    (void)imports_.cancel(id, tools_.jobs());
}

}  // namespace seventhslide::app
