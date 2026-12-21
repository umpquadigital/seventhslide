#pragma once

// A PowerPoint presentation brought in as an image folder: its slides as
// pictures, made by the PowerPoint installed on this computer
// (powerpoint_export.hpp), in a new folder of the Images tab named for the
// presentation, in slide order. Nothing else of the presentation comes in.
// Only Windows has a PowerPoint it drives: elsewhere ``available`` is false,
// and the Images tab offers nothing.
//
// PowerPoint writes the pictures into a staging folder in the Images media
// folder, as one job on the media tools' jobs (ToolsController); once it is
// done, they are taken into the library together with their folder, in one
// transaction (MediaImporter::adopt_staged_batch), and the staging folder
// goes afterwards, whatever happened.
//
// SessionFacade owns one and exposes it as `session.powerPoint`.

#include "tool_job_list.hpp"
#include "tool_jobs.hpp"

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace seventhslide::app {

class MediaController;
class OpenLibrary;
class ToolsController;

class PowerPointController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns PowerPoint imports: session.powerPoint")

    /// PowerPoint is installed here, so a presentation can be brought in.
    Q_PROPERTY(bool available READ available CONSTANT)
    /// A file dialog's filters for choosing a presentation.
    Q_PROPERTY(QStringList nameFilters READ nameFilters CONSTANT)
    /// An import has not finished.
    Q_PROPERTY(bool importing READ importing NOTIFY jobsChanged)
    /// Every import that has not finished, in the order they run: ``id``,
    /// ``title`` (the presentation's file name), ``running`` (false while it
    /// waits its turn), ``progress`` (0 to 1).
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
    /// 0 to 1 across them.
    Q_PROPERTY(double progress READ progress NOTIFY jobsChanged)

public:
    PowerPointController(ToolsController& tools,
                         OpenLibrary& library,
                         MediaController& media,
                         QObject* parent = nullptr);
    ~PowerPointController() override;

    PowerPointController(const PowerPointController&) = delete;
    PowerPointController& operator=(const PowerPointController&) = delete;
    PowerPointController(PowerPointController&&) = delete;
    PowerPointController& operator=(PowerPointController&&) = delete;

    /// Bring presentation ``file`` (a path or file URL) in as a new image
    /// folder inside ``folderId`` (-1: the top), named for the file. Returns
    /// a request id; ``importFinished`` reports it once, from the event loop:
    /// ``{ok, error, folderId, parentId, count}``: the new folder, and the
    /// one it went into (-1: the top, as when the folder asked for was
    /// deleted meanwhile).
    Q_INVOKABLE qint64 importSlides(const QString& file, qint64 folderId);

    /// Stop import ``id`` (from ``jobs``). It reports as stopped and leaves
    /// nothing behind.
    Q_INVOKABLE void cancelImport(qint64 id);

    [[nodiscard]] bool available() const;
    [[nodiscard]] static QStringList nameFilters();
    [[nodiscard]] bool importing() const noexcept { return !imports_.empty(); }
    [[nodiscard]] QVariantList jobs() const;
    [[nodiscard]] double progress() const;

    // ---- For tests ----------------------------------------------------
    /// What makes an import's job in place of PowerPoint's: given the
    /// presentation and the folder to write ``<n>.png`` into. Its progress
    /// is read as PowerPoint's is.
    using ExportJob = std::function<std::optional<ToolJobSpec>(const std::filesystem::path& source,
                                                               const std::filesystem::path& out_dir)>;
    void set_export_job_for_tests(ExportJob make) { export_for_tests_ = std::move(make); }

signals:
    void importFinished(qint64 requestId, const QVariantMap& result);
    void jobsChanged();

private:
    struct Import {
        qint64 id = 0;
        /// The presentation's file name.
        std::string title;
        std::filesystem::path source;
        /// Where its folder goes: nullopt for the top.
        std::optional<std::int64_t> parent_folder;
        /// The library it goes into: one opened meanwhile does not get it.
        std::filesystem::path media_root;
        std::filesystem::path staging;
        qint64 job_id = 0;
        bool cancelled = false;
    };

    void on_exported(qint64 id, const ToolJob& job);
    /// Take the pictures PowerPoint made for ``import`` into the library, in
    /// a folder of their own, and finish it.
    void take_in(Import& import);
    /// Take import ``id`` off the list, its staging folder gone, and report
    /// it: ``error`` empty for one that went in.
    void finish(qint64 id, const QString& error, std::int64_t folder_id = -1, int count = 0);
    /// An import that cannot start, reported from the event loop.
    qint64 refuse(const QString& why);

    ToolsController& tools_;
    OpenLibrary& library_;
    MediaController& media_;
    const bool installed_;
    ToolJobList<Import> imports_;
    qint64 last_id_ = 0;
    ExportJob export_for_tests_;
};

}  // namespace seventhslide::app
