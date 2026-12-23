#pragma once

// What export_controller.cpp and export_bundle.cpp share. The controller
// fills a Freeform file's or a service package's job on the GUI thread;
// export_bundle.cpp writes it on a worker thread, with the file helpers
// every export writes with. Private to src/app.

#include "export_controller.hpp"

#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::app {

class PreviewResources;

// --- Writing files (export_controller.cpp) ------------------------------------

/// A path as the system writes it (backslashes on Windows, whichever way a
/// folder chosen as a URL came in), through UTF-16 so no code page is
/// involved.
[[nodiscard]] QString path_text(const std::filesystem::path& path);

/// A hidden name in ``dir`` to write a file under until it is whole.
[[nodiscard]] std::filesystem::path staging_path(const std::filesystem::path& dir);

/// ``n`` written in at least two digits, and as many as ``count`` needs, so
/// the names sort in order.
[[nodiscard]] std::string padded(std::size_t n, std::size_t count);

[[nodiscard]] QByteArray png_bytes(const QImage& image);

/// ``title`` as a file's name, without ``extension`` when it ends in it
/// ("Bake sale.png" and ".png" give "Bake sale").
[[nodiscard]] std::string title_stem(std::string_view title, std::string_view extension);

// --- Freeform files and service packages (export_bundle.cpp) ------------------

/// What the files a document names are, read off the library on the GUI
/// thread so the worker can find them: the media folder, the themes' folder,
/// and the library's titles of its pictures and videos.
struct MediaIndex {
    std::filesystem::path media_root;
    std::filesystem::path theme_dir;
    std::map<std::string, std::string, std::less<>> picture_titles;
    std::map<std::string, std::string, std::less<>> video_titles;
};

/// What every Freeform file and package reads, copied off the session and
/// the library on the GUI thread.
struct BundleJob {
    exchange::BundleSource source;
    std::vector<model::OutputConfig> outputs;
    std::vector<std::string> theme_priority;
    std::string ccli_licence_number;
    theme::OutputThemeMap service_themes;
    std::filesystem::path file;
    int skipped = 0;
    QStringList notes;
};

/// A package's own: its rows and what they need to be found.
struct PackageJob : BundleJob {
    MediaIndex media;
    std::vector<db::LibraryFont> fonts;
    std::vector<model::ServiceItem> rows;
    std::map<std::string, std::string, std::less<>> stack_names;
    model::Service service;
    /// The service's own.
    std::vector<model::Timer> timers;
    /// Each loose file's name in the package -> what it was named for.
    std::map<std::string, std::string, std::less<>> loose_titles;
};

/// A plain file name: not empty, ".", ".." or holding a separator.
[[nodiscard]] bool plain_name(std::string_view name);

/// Every file ``doc`` names, found, into ``media``; the sync places of those
/// not on this computer into ``missing``.
void find_files(const MediaIndex& index, const freeform::Document& doc,
                std::map<std::string, exchange::FileToPack, std::less<>>& media, std::vector<std::string>* missing);

/// The faces of every family the items name, and the families with none.
void find_fonts(const std::vector<db::LibraryFont>& library, const std::filesystem::path& media_root,
                exchange::BundleSource& source);

/// The ids of ``outputs``.
[[nodiscard]] std::set<std::string, std::less<>> output_ids(const std::vector<model::OutputConfig>& outputs);

/// A document too large for a library record to hold, which no library
/// could import.
[[nodiscard]] bool too_large(const freeform::Document& doc);

[[nodiscard]] db::MediaKind media_kind_of(model::ContentKind kind) noexcept;

/// Worker thread. Freeform file ``job`` at ``job.file``.
[[nodiscard]] ExportOutcome write_freeform_file(BundleJob& job, PreviewResources& previews,
                                                const ExportProgress& progress);

/// Worker thread. Package ``job`` at ``job.file``: its rows converted, its
/// Freeform file written under a hidden name, then packed with the rows'
/// files.
[[nodiscard]] ExportOutcome write_package_file(PackageJob& job, PreviewResources& previews,
                                               const ExportProgress& progress);

}  // namespace seventhslide::app
