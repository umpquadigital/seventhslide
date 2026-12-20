// Freeform files and service packages, written on a worker thread from the
// jobs the export controller fills (see export_bundle_internal.hpp).

#include "export_bundle_internal.hpp"

#include "preview_resources.hpp"

#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/exchange/adapt.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/limits.hpp>
#include <seventhslide/freeform/media_refs.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/session/still_frames.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_picks.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/file_copy.hpp>
#include <seventhslide/util/file_name.hpp>
#include <seventhslide/util/leaf_filename.hpp>
#include <seventhslide/util/strings.hpp>

#include <QSize>
#include <QString>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace fs = std::filesystem;

namespace {

/// How wide an item's preview in a Freeform file is drawn.
constexpr int k_preview_width = 480;

}  // namespace

[[nodiscard]] bool plain_name(std::string_view name)
{
    return !name.empty() && name != "." && name != ".."
           && name.find_first_of("/\\") == std::string_view::npos;
}

namespace {

/// ``title`` without ``filename``'s extension when it ends in it, as a name
/// for a file of the package ("Bake sale.png" -> "Bake sale").
[[nodiscard]] std::string title_stem(std::string_view title, std::string_view filename)
{
    const auto ext = fs::path(std::string(filename)).extension().string();
    if (!ext.empty() && title.size() > ext.size() && util::iequals(title.substr(title.size() - ext.size()), ext)) {
        title.remove_suffix(ext.size());
    }
    return util::portable_file_name(title, "Untitled");
}

/// Where the file ``ref`` (a library file's name, a document's own file, or
/// a ``/static/...`` URL) is, what it is called, and its place as sync names
/// it (``images/<name>``, ``freeform_media/<owner>/<name>``). Its path is left empty when it is not on this
/// computer. Only the three folders a document's files are in are looked
/// in, unlike ``render::resolve_static_asset``, which serves every one.
struct FoundFile {
    exchange::FileToPack file;
    std::string sync_path;
};

[[nodiscard]] FoundFile find_file(const MediaIndex& index, std::string_view ref, canvas::MediaRefKind kind)
{
    FoundFile found;
    found.file.kind = kind;
    if (const auto own = freeform::own_media_of(ref)) {
        // A document's own file, called what it was brought in as.
        auto path = freeform::own_media_path(index.media_root, *own);
        found.file.title = freeform::own_media_title(own->name);
        found.sync_path = std::string(model::k_freeform_media_subdir) + "/" + own->place();
        std::error_code ec;
        if (!index.media_root.empty() && fs::is_regular_file(path, ec)) {
            found.file.path = std::move(path);
        }
        return found;
    }
    const bool video = kind == canvas::MediaRefKind::Video;
    std::string_view sub = db::media_subdir(video ? db::MediaKind::Video : db::MediaKind::Image);
    std::string_view name;
    constexpr std::string_view k_static = "/static/";
    if (ref.starts_with(k_static)) {
        const auto rest = ref.substr(k_static.size());
        const auto slash = rest.find('/');
        if (slash == std::string_view::npos) {
            return found;
        }
        sub = rest.substr(0, slash);
        name = rest.substr(slash + 1);
    } else {
        name = model::media_basename(ref);
    }
    if (!plain_name(name)) {
        return found;
    }
    fs::path path;
    if (sub == model::k_theme_backgrounds_subdir) {
        path = index.theme_dir / std::string(name);
        // A theme's file's own name is no one's to read.
        found.file.title = "Background";
    } else if (sub == model::k_images_subdir || sub == model::k_videos_subdir) {
        path = index.media_root / std::string(sub) / std::string(name);
        const auto& titles = sub == model::k_videos_subdir ? index.video_titles : index.picture_titles;
        const auto it = titles.find(name);
        // A file the library has no title for leaves it to the importer
        // ("Imported picture"), not its opaque name.
        found.file.title = it != titles.end() ? it->second : std::string();
        found.sync_path = std::string(sub) + "/" + std::string(name);
    } else {
        return found;
    }
    std::error_code ec;
    if (!index.media_root.empty() && fs::is_regular_file(path, ec)) {
        found.file.path = std::move(path);
    }
    return found;
}

}  // namespace

void find_files(const MediaIndex& index, const freeform::Document& doc,
                std::map<std::string, exchange::FileToPack, std::less<>>& media, std::vector<std::string>* missing)
{
    freeform::visit_document_media(doc, [&](const std::string& ref, canvas::MediaRefKind kind) {
        if (ref.empty() || media.contains(ref)) {
            return;
        }
        auto found = find_file(index, ref, kind);
        if (found.file.path.empty() && missing != nullptr && !found.sync_path.empty()) {
            missing->push_back(found.sync_path);
        }
        media.emplace(ref, std::move(found.file));
    });
}

void find_fonts(const std::vector<db::LibraryFont>& library, const fs::path& media_root,
                exchange::BundleSource& source)
{
    // Each family once, case aside, as the documents first spell it.
    std::map<std::string, std::string> families;
    for (const auto& item : source.items) {
        for (const auto& family : db::font_families_named_in(item.document.to_json())) {
            families.try_emplace(util::to_lower(family), family);
        }
    }
    std::set<std::string> found;
    for (const auto& [family, spelled] : families) {
        bool any = false;
        for (const auto& font : library) {
            if (util::to_lower(font.family) == family) {
                if (found.insert(font.filename).second) {
                    source.fonts.push_back({media_root / std::string(model::k_fonts_subdir) / font.filename, font});
                }
                any = true;
            }
        }
        if (!any) {
            source.fonts_not_included.push_back(spelled);
        }
    }
}

[[nodiscard]] std::set<std::string, std::less<>> output_ids(const std::vector<model::OutputConfig>& outputs)
{
    std::set<std::string, std::less<>> ids;
    for (const auto& oc : outputs) {
        ids.insert(oc.id);
    }
    return ids;
}

[[nodiscard]] bool too_large(const freeform::Document& doc)
{
    // In the file each reference is an entry's name, which may be longer
    // than the library's (``media/<64 hex>.ext``): room is left for that.
    std::size_t refs = 0;
    freeform::visit_document_media(doc, [&refs](const std::string& ref, canvas::MediaRefKind) {
        refs += ref.empty() ? 0 : 1;
    });
    const std::size_t room = 96 * refs;
    return doc.to_json().dump().size() + room > db::k_largest_record;
}

namespace {

/// Worker thread. Item ``doc``'s first slide, drawn small, as PNG; empty
/// when it has none.
[[nodiscard]] std::string preview_png(const freeform::Document& doc, const session::StackBuildContext& ctx,
                                      PreviewResources& previews)
{
    const session::StillSource source = session::LiveFreeformContent{doc.name, doc, std::nullopt};
    for (const auto& deck : doc.decks) {
        const auto* oc = model::find_output_by_id(ctx.outputs, deck.output_id);
        if (oc == nullptr) {
            continue;
        }
        auto frame = session::first_still_frame(source, ctx, deck.output_id);
        if (!frame) {
            continue;
        }
        const auto canvas = model::output_canvas(*oc);
        render::StillPaint still;
        still.frame = scene::share_frame(std::move(*frame));
        still.size = QSize(canvas.width, canvas.height);
        still.cache = previews.image_cache();
        still.faces = &previews.measurer().faces();
        const auto image = render::paint_still(still).scaledToWidth(k_preview_width, Qt::SmoothTransformation);
        const auto png = png_bytes(image);
        return std::string(png.constData(), static_cast<std::size_t>(png.size()));
    }
    return {};
}

[[nodiscard]] exchange::Progress bundle_progress(const ExportProgress& progress, double from, double to)
{
    return [&progress, from, to](std::uint64_t done, std::uint64_t total) {
        if (progress.stopped()) {
            return false;
        }
        const double part = total == 0 ? 1.0 : static_cast<double>(done) / static_cast<double>(total);
        progress.report(from + (to - from) * part);
        return true;
    };
}

/// What did not go, as notes for people.
void note_left_out(const exchange::WriteOutcome& written, ExportOutcome& out)
{
    // A file with no title of its own (see find_file) is said as what it is.
    for (const auto& title : written.media_not_included) {
        out.notes.push_back(
            title.empty() ? ExportController::tr("A picture or video is not on this computer, so it is not in the file.")
                          : ExportController::tr("“%1” is not on this computer, so it is not in the file.")
                                .arg(QString::fromStdString(title)));
    }
    for (const auto& title : written.media_unreadable) {
        out.notes.push_back(
            title.empty() ? ExportController::tr("A picture or video could not be read, so it is not in the file.")
                          : ExportController::tr("“%1” could not be read, so it is not in the file.")
                                .arg(QString::fromStdString(title)));
    }
    for (const auto& family : written.fonts_not_included) {
        out.notes.push_back(ExportController::tr("The library has no font “%1”, so it is not in the file.")
                                .arg(QString::fromStdString(family)));
    }
    for (const auto& face : written.font_files_unreadable) {
        out.notes.push_back(ExportController::tr("The font file of “%1” could not be read, so it is not in the file.")
                                .arg(QString::fromStdString(face)));
    }
}

/// The files a package's rows bring, each once, named for their rows.
class LooseFiles {
public:
    LooseFiles(const MediaIndex& media, std::size_t rows) : media_(media), rows_(rows) {}

    /// Library file ``filename`` of ``kind``, if it is here: its path.
    [[nodiscard]] std::optional<fs::path> here(db::MediaKind kind, const std::string& filename) const
    {
        if (!plain_name(filename)) {
            return std::nullopt;
        }
        auto path = media_.media_root / std::string(db::media_subdir(kind)) / filename;
        std::error_code ec;
        return fs::is_regular_file(path, ec) ? std::optional<fs::path>(std::move(path)) : std::nullopt;
    }

    /// ``path`` in the package as ``Media/NN <name>`` (``row`` from 1), or the
    /// name it already has there. ``within`` puts it in a folder of its own
    /// ("NN Notices/MM <name>").
    std::string add(const fs::path& path, std::size_t row, std::string_view name, std::string_view within = {},
                    std::size_t at = 0, std::size_t of = 0)
    {
        const auto key = path.string();
        if (const auto it = by_path_.find(key); it != by_path_.end()) {
            return it->second;
        }
        const auto ext = util::to_lower(path.extension().string());
        std::string entry = std::string(exchange::k_package_media_dir) + padded(row, rows_) + " ";
        entry += within.empty() ? std::string(name) + ext
                                : std::string(within) + "/" + padded(at, of) + " " + std::string(name) + ext;
        by_path_.emplace(key, entry);
        titles_.emplace(entry, std::string(name));
        files_.push_back({entry, path});
        return entry;
    }

    [[nodiscard]] const std::vector<exchange::LooseFile>& files() const noexcept { return files_; }
    /// What a loose file was named for.
    [[nodiscard]] std::string title_of(const std::string& entry) const
    {
        const auto it = titles_.find(entry);
        return it != titles_.end() ? it->second : entry;
    }

private:
    const MediaIndex& media_;
    std::size_t rows_;
    std::map<std::string, std::string, std::less<>> by_path_;
    std::map<std::string, std::string, std::less<>> titles_;
    std::vector<exchange::LooseFile> files_;
};

}  // namespace

[[nodiscard]] db::MediaKind media_kind_of(model::ContentKind kind) noexcept
{
    return kind == model::ContentKind::Video   ? db::MediaKind::Video
           : kind == model::ContentKind::Audio ? db::MediaKind::Audio
                                               : db::MediaKind::Image;
}

namespace {

/// Worker thread: what one row of a package is in its rundown, into ``row``.
/// False when it goes nowhere (an item with no slides to carry).
[[nodiscard]] bool package_row(PackageJob& job, const session::StackBuildContext& ctx, const model::ServiceItem& item,
                               std::size_t place, LooseFiles& loose, exchange::RundownRow& row)
{
    const auto& data = item.data;
    const auto text = [&data](const char* key) {
        const auto it = data.find(key);
        return it != data.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto row_title = [&row] { return QString::fromStdString(row.title); };
    switch (row.kind) {
    case model::ContentKind::Song:
    case model::ContentKind::Bible:
    case model::ContentKind::Freeform: {
        auto doc = session::freeform_from_service_item(item, ctx);
        if (!doc || !exchange::keep_decks_of(*doc, output_ids(job.outputs))) {
            ++job.skipped;
            job.notes.push_back(ExportController::tr("“%1” has no slides to carry, so it is not in the file.").arg(row_title()));
            return false;
        }
        if (too_large(*doc)) {
            ++job.skipped;
            job.notes.push_back(
                ExportController::tr("“%1” is larger than a library item may be, so it is not in the file.").arg(row_title()));
            return false;
        }
        if (const auto why = freeform::limits_refusal(*doc); !why.empty()) {
            ++job.skipped;
            job.notes.push_back(ExportController::tr("“%1” is not in the file. %2")
                                    .arg(row_title(), QString::fromStdString(why)));
            return false;
        }
        doc->name = row.title;
        job.source.items.push_back({row.title, {}, {}, std::move(*doc), {}});
        row.item = exchange::item_entry(job.source.items.size());
        return true;
    }
    case model::ContentKind::Image:
    case model::ContentKind::Video:
    case model::ContentKind::Audio: {
        const auto filename = text("filename");
        if (const auto path = loose.here(media_kind_of(row.kind), filename)) {
            row.files = {loose.add(*path, place, title_stem(row.title, filename))};
        } else {
            // The row goes all the same, without its file.
            job.notes.push_back(
                ExportController::tr("The file of “%1” is not on this computer, so the row goes without it.").arg(row_title()));
        }
        for (const char* key : {"autoplay", "loop"}) {
            if (const auto it = data.find(key); it != data.end() && it->is_boolean()) {
                row.data[key] = *it;
            }
        }
        if (row.kind == model::ContentKind::Audio) {
            if (const auto it = data.find(model::k_audio_fades_key); it != data.end()) {
                if (auto kept = model::set_audio_fades(*it); !kept.empty()) {
                    row.data[std::string(model::k_audio_fades_key)] = std::move(kept);
                }
            }
        }
        return true;
    }
    case model::ContentKind::ImageFolder: {
        const auto folder_name = text("folder_name").empty() ? row.title : text("folder_name");
        const auto folder = util::portable_file_name(folder_name, "Pictures");
        const auto images = data.find("images");
        const std::size_t count = images != data.end() && images->is_array() ? images->size() : 0;
        std::size_t missing = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& v = (*images)[i];
            const auto filename = v.is_string() ? v.get<std::string>() : std::string();
            const auto path = loose.here(db::MediaKind::Image, filename);
            if (!path) {
                ++missing;
                continue;
            }
            const auto title_it = job.media.picture_titles.find(filename);
            const auto title = title_it != job.media.picture_titles.end() ? title_it->second : filename;
            row.files.push_back(loose.add(*path, place, title_stem(title, filename), folder, i + 1, count));
        }
        if (missing > 0) {
            job.notes.push_back(ExportController::tr("%n of the %1 pictures of “%2” are not on this computer, so they are not in "
                                    "the file.",
                                    "", static_cast<int>(missing))
                                    .arg(count)
                                    .arg(row_title()));
        }
        row.data["folder_name"] = folder_name;
        return true;
    }
    case model::ContentKind::Web: {
        auto page = model::web_page_from_item_data(data);
        page.id.reset();  // a row of this library alone
        row.data = model::web_item_data(page);
        return true;
    }
    case model::ContentKind::Live:
        // As the row holds it, a stream's key with it: without it, the row
        // would not play where it lands.
        row.data = model::live_item_data(model::live_source_from_item_data(data));
        return true;
    case model::ContentKind::Divider:
        return true;
    case model::ContentKind::Empty:
        return false;
    }
    return false;
}

/// Worker thread: a package's rows into ``job.source`` (its items and its
/// rundown), and the files they bring.
[[nodiscard]] std::vector<exchange::LooseFile> package_rows(PackageJob& job, const session::StackBuildContext& ctx,
                                                            const ExportProgress& progress, double share)
{
    LooseFiles loose(job.media, job.rows.size());
    exchange::Rundown rundown;
    rundown.name = job.service.name;
    rundown.tags = job.service.tags;
    rundown.service_at = job.service.service_at;
    rundown.audio_fades = job.service.audio_fades;
    std::map<std::int64_t, std::size_t> place_of;  // row id -> place in the rundown
    std::vector<std::vector<std::int64_t>> also_of;
    for (std::size_t r = 0; r < job.rows.size(); ++r) {
        if (progress.stopped()) {
            return {};
        }
        const auto& item = job.rows[r];
        exchange::RundownRow row;
        row.kind = item.kind();
        row.title = item.title();
        if (!package_row(job, ctx, item, r + 1, loose, row)) {
            continue;
        }
        if (const auto stack = model::service_item_stack_id(item); !stack.empty()) {
            row.stack_id = stack;
            const auto it = job.stack_names.find(stack);
            row.stack_name = it != job.stack_names.end() ? it->second : std::string();
        }
        if (item.item_id) {
            place_of[*item.item_id] = rundown.rows.size();
        }
        also_of.push_back(model::service_item_also_play(item));
        rundown.rows.push_back(std::move(row));
        progress.report(share * static_cast<double>(r + 1) / static_cast<double>(job.rows.size()));
    }
    for (std::size_t r = 0; r < rundown.rows.size(); ++r) {
        for (const auto id : also_of[r]) {
            if (const auto it = place_of.find(id); it != place_of.end() && it->second != r) {
                rundown.rows[r].also_play.push_back(it->second);
            }
        }
    }
    job.source.rundown = std::move(rundown);
    for (const auto& f : loose.files()) {
        job.loose_titles.emplace(f.name, loose.title_of(f.name));
    }
    return loose.files();
}

/// Removes the files it is given unless told they were kept.
class StagedFiles {
public:
    StagedFiles() = default;
    StagedFiles(const StagedFiles&) = delete;
    StagedFiles& operator=(const StagedFiles&) = delete;
    ~StagedFiles()
    {
        for (const auto& path : paths_) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
    /// ``path``, to be removed; a copy, as the list grows.
    fs::path add(fs::path path)
    {
        paths_.push_back(path);
        return path;
    }
    void keep(const fs::path& path) { std::erase(paths_, path); }

private:
    std::vector<fs::path> paths_;
};

/// Worker thread: each item's preview, from ``from`` to ``to`` of the way.
[[nodiscard]] bool draw_previews(BundleJob& job, const session::StackBuildContext& ctx, PreviewResources& previews,
                                 const ExportProgress& progress, double from, double to)
{
    auto& items = job.source.items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (progress.stopped()) {
            return false;
        }
        items[i].preview_png = preview_png(items[i].document, ctx, previews);
        progress.report(from + (to - from) * static_cast<double>(i + 1) / static_cast<double>(items.size()));
    }
    return true;
}

}  // namespace

[[nodiscard]] ExportOutcome write_freeform_file(BundleJob& job, PreviewResources& previews,
                                                const ExportProgress& progress)
{
    ExportOutcome out;
    out.path = path_text(job.file);
    out.skipped = job.skipped;
    out.notes = job.notes;
    const session::StackBuildContext ctx{previews.measurer(), job.outputs, job.theme_priority,
                                         job.ccli_licence_number, job.service_themes};
    if (!draw_previews(job, ctx, previews, progress, 0.0, 0.15)) {
        out.stopped = true;
        return out;
    }
    StagedFiles staged;
    const auto bundle = staged.add(staging_path(job.file.parent_path()));
    const auto written = exchange::write_bundle(job.source, bundle, bundle_progress(progress, 0.15, 1.0));
    if (written.stopped || progress.stopped()) {
        out.stopped = true;
        return out;
    }
    if (!written.ok) {
        out.errors.push_back(QString::fromStdString(written.error));
        return out;
    }
    note_left_out(written, out);
    if (!util::move_file_durably(bundle, job.file)) {
        out.errors.push_back(ExportController::tr("Could not save %1.").arg(path_text(job.file)));
        return out;
    }
    staged.keep(bundle);
    out.count = static_cast<int>(job.source.items.size());
    return out;
}

[[nodiscard]] ExportOutcome write_package_file(PackageJob& job, PreviewResources& previews,
                                               const ExportProgress& progress)
{
    ExportOutcome out;
    out.path = path_text(job.file);
    const session::StackBuildContext ctx{previews.measurer(), job.outputs, job.theme_priority,
                                         job.ccli_licence_number, job.service_themes};
    const auto loose = package_rows(job, ctx, progress, 0.15);
    if (progress.stopped()) {
        out.stopped = true;
        return out;
    }
    // The items' files are found here: what a conversion names (a theme's
    // own picture) is known only now.
    for (const auto& item : job.source.items) {
        find_files(job.media, item.document, job.source.media, nullptr);
    }
    find_fonts(job.fonts, job.media.media_root, job.source);
    out.skipped = job.skipped;
    out.notes = job.notes;
    if (!job.source.rundown || job.source.rundown->rows.empty()) {
        out.errors.push_back(ExportController::tr("This service has nothing in it to export."));
        return out;
    }
    if (!draw_previews(job, ctx, previews, progress, 0.15, 0.25)) {
        out.stopped = true;
        return out;
    }

    StagedFiles staged;
    const auto dir = job.file.parent_path();
    const auto bundle = staged.add(staging_path(dir));
    const auto written = exchange::write_bundle(job.source, bundle, bundle_progress(progress, 0.25, 0.6));
    if (written.stopped || progress.stopped()) {
        out.stopped = true;
        return out;
    }
    if (!written.ok) {
        out.errors.push_back(QString::fromStdString(written.error));
        return out;
    }
    note_left_out(written, out);
    const auto zip = staged.add(staging_path(dir));
    const auto bundle_name =
        util::portable_file_name(job.service.name, "Service") + std::string(exchange::k_bundle_extension);
    const auto packed = exchange::write_package(zip, bundle_name, bundle, loose, bundle_progress(progress, 0.6, 1.0));
    if (packed.stopped || progress.stopped()) {
        out.stopped = true;
        return out;
    }
    if (!packed.ok) {
        out.errors.push_back(QString::fromStdString(packed.error));
        return out;
    }
    for (const auto& name : packed.media_not_included) {
        const auto it = job.loose_titles.find(name);
        out.notes.push_back(ExportController::tr("“%1” could not be read, so it is not in the file.")
                                .arg(QString::fromStdString(it != job.loose_titles.end() ? it->second : name)));
    }
    if (!util::move_file_durably(zip, job.file)) {
        out.errors.push_back(ExportController::tr("Could not save %1.").arg(path_text(job.file)));
        return out;
    }
    staged.keep(zip);
    out.count = static_cast<int>(job.source.rundown ? job.source.rundown->rows.size() : 0);
    return out;
}

}  // namespace seventhslide::app
