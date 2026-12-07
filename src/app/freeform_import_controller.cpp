// Import of Freeform files and service packages (see the header).

#include "freeform_import_controller.hpp"

#include "freeform_import_internal.hpp"
#include "entry_error.hpp"
#include "font_controller.hpp"
#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "local_file_path.hpp"
#include "media_controller.hpp"
#include "open_library.hpp"
#include "refusals.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/exchange/adapt.hpp>
#include <seventhslide/exchange/bundle.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/geom/canvas_presets.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/media/convert.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/file_copy.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/unique_name.hpp>

#include <QByteArray>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

Q_LOGGING_CATEGORY(lcImport, "seventhslide.import")

namespace fs = std::filesystem;

/// Progress reaches the GUI thread at most this often.
constexpr auto k_progress_interval = std::chrono::milliseconds(100);

[[nodiscard]] db::MediaKind kind_of(canvas::MediaRefKind kind) noexcept
{
    return kind == canvas::MediaRefKind::Video ? db::MediaKind::Video : db::MediaKind::Image;
}

[[nodiscard]] std::vector<exchange::LibraryOutput> library_outputs(const session::Session& session)
{
    std::vector<exchange::LibraryOutput> out;
    for (const auto& oc : session.outputs()) {
        out.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    return out;
}

[[nodiscard]] QString size_text(geom::CanvasSize size)
{
    return QStringLiteral("%1×%2").arg(size.width).arg(size.height);
}

/// "Easter / Sunday": where the file's folder ``key`` is.
[[nodiscard]] QString folder_path(const exchange::Manifest& m, const std::string& key)
{
    QStringList parts;
    std::string at = key;
    for (std::size_t steps = 0; !at.empty() && steps <= m.folders.size(); ++steps) {
        const auto it = std::ranges::find(m.folders, at, &exchange::BundleFolder::key);
        if (it == m.folders.end()) {
            break;
        }
        parts.prepend(q(it->name));
        at = it->parent;
    }
    return parts.join(QStringLiteral(" / "));
}

/// A loose file's title: its name without the row's number before it.
[[nodiscard]] std::string loose_title(std::string_view name)
{
    auto title = fs::path(std::string(name)).stem().string();
    const auto space = title.find(' ');
    if (space != std::string::npos && space > 0
        && std::all_of(title.begin(), title.begin() + static_cast<std::ptrdiff_t>(space),
                       util::is_digit)) {
        title = title.substr(space + 1);
    }
    return title;
}

/// The preview of item ``n`` of ``file`` as a ``data:`` URL, or empty.
[[nodiscard]] QString preview_url(const exchange::OpenedFile& file, std::size_t n)
{
    const auto png = exchange::read_preview(file, n);
    if (png.empty()) {
        return {};
    }
    return QStringLiteral("data:image/png;base64,")
           + QString::fromLatin1(QByteArray(png.data(), static_cast<qsizetype>(png.size())).toBase64());
}

}  // namespace

FreeformImportController::FreeformImportController(session::Session& session,
                                                   OpenLibrary& open_library,
                                                   FreeformLibraryController& freeform,
                                                   MediaController& media,
                                                   FontController& fonts,
                                                   LibraryController& library,
                                                   QObject* parent)
    : QObject(parent)
    , session_(session)
    , open_library_(open_library)
    , freeform_(freeform)
    , media_(media)
    , fonts_(fonts)
    , library_(library)
{
    pool_.setMaxThreadCount(1);
}

FreeformImportController::~FreeformImportController()
{
    cancelled_->store(true);
    pool_.waitForDone();
}

void FreeformImportController::set_busy(bool busy)
{
    if (busy_ != busy) {
        busy_ = busy;
        emit busyChanged();
    }
    if (!busy) {
        set_progress(0.0);
    }
}

void FreeformImportController::set_progress(double progress)
{
    if (progress_ != progress) {
        progress_ = progress;
        emit progressChanged();
    }
}

std::string FreeformImportController::library_key() const
{
    auto* db = open_library_.database();
    if (db == nullptr) {
        return {};
    }
    try {
        return db::library_uid(*db) + "|" + open_library_.media_root().string();
    } catch (const std::exception&) {
        return {};
    }
}

QString FreeformImportController::freeformFilePatterns() const
{
    return QStringLiteral("*%1 *%2").arg(QString::fromUtf8(exchange::k_single_extension),
                                         QString::fromUtf8(exchange::k_bundle_extension));
}

QString FreeformImportController::packageFilePatterns() const
{
    return QStringLiteral("*") + QString::fromUtf8(exchange::k_package_extension);
}

QString FreeformImportController::why_not_here() const
{
    if (open_library_.database() == nullptr || open_library_.media_root().empty() || freeform_.repo() == nullptr) {
        return refusal::no_library();
    }
    if (open_library_.read_only()) {
        return tr("This computer is a viewer of this library, so nothing can be imported into it.");
    }
    return {};
}

qint64 FreeformImportController::refuse_read(const QString& why)
{
    const qint64 id = ++last_request_id_;
    QMetaObject::invokeMethod(
        this, [this, id, why] { emit fileRead(id, {{QStringLiteral("error"), why}}); }, Qt::QueuedConnection);
    return id;
}

qint64 FreeformImportController::refuse_import(const QString& why)
{
    const qint64 id = ++last_request_id_;
    QMetaObject::invokeMethod(
        this,
        [this, id, why] {
            emit importFinished(id, {{QStringLiteral("ok"), false}, {QStringLiteral("error"), why}});
        },
        Qt::QueuedConnection);
    return id;
}

void FreeformImportController::discardRead()
{
    read_.reset();
    read_name_.clear();
    read_library_.clear();
    read_previews_.clear();
}

void FreeformImportController::cancel()
{
    cancelled_->store(true);
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
}

void FreeformImportController::library_closing()
{
    cancel();
    discardRead();
}

qint64 FreeformImportController::readFile(const QString& url)
{
    if (busy_) {
        return refuse_read(tr("An import is already under way."));
    }
    if (const auto why = why_not_here(); !why.isEmpty()) {
        return refuse_read(why);
    }
    const auto path = local_path_from_qml(url);
    if (path.empty()) {
        return refuse_read(tr("Choose a file to import."));
    }
    discardRead();
    const qint64 id = ++last_request_id_;
    set_busy(true);
    pool_.start([this, id, path, key = library_key(), cancelled = cancelled_] {
        std::string refusal;
        std::shared_ptr<exchange::OpenedFile> file;
        QStringList previews;
        try {
            if (auto opened = exchange::open_freeform_file(path, refusal)) {
                file = std::make_shared<exchange::OpenedFile>(std::move(*opened));
                for (std::size_t i = 0; i < file->manifest.items.size() && !cancelled->load(); ++i) {
                    previews.push_back(preview_url(*file, i));
                }
            }
        } catch (const std::exception& ex) {
            qCWarning(lcImport) << "reading" << path.string().c_str() << ex.what();
            file.reset();
            refusal = FreeformImportController::tr("The file could not be read.").toStdString();
        }
        QMetaObject::invokeMethod(
            this,
            [this, id, path, key, cancelled, file = std::move(file), refusal = std::move(refusal),
             previews = std::move(previews)] {
                set_busy(false);
                if (cancelled->load()) {
                    emit fileRead(id, {{QStringLiteral("error"), stopped_text()}});
                    return;
                }
                if (key != library_key()) {
                    emit fileRead(id, {{QStringLiteral("error"), tr("The library changed while the file was read.")}});
                    return;
                }
                if (!file) {
                    emit fileRead(id, {{QStringLiteral("error"), q(refusal)}});
                    return;
                }
                read_ = file;
                read_name_ = path.stem().string();
                read_library_ = key;
                read_previews_ = previews;
                emit fileRead(id, summary());
            },
            Qt::QueuedConnection);
    });
    return id;
}

/// ``{fileName, defaultFolderName, kind, items: [{index, name, folder, preview,
/// refusal}], outputs: [{index, id, name, size, shape, choices: [{id, name,
/// label}], suggested}], pictures, videos, bytes (and bytesText, as people
/// read a size: "4.8 MB"), fonts, notIncluded,
/// service: {name, rows, notes}}``; ``service`` only for a rundown.
QVariantMap FreeformImportController::summary() const
{
    QVariantMap out;
    if (!read_) {
        out.insert(QStringLiteral("error"), tr("Nothing has been read."));
        return out;
    }
    const auto& m = read_->manifest;
    out.insert(QStringLiteral("fileName"), q(read_name_));
    out.insert(QStringLiteral("kind"), read_->package ? QStringLiteral("package")
                                       : m.items.size() == 1 ? QStringLiteral("item")
                                                             : QStringLiteral("bundle"));
    out.insert(QStringLiteral("defaultFolderName"),
               m.items.size() == 1 && !read_->rundown ? QString() : q(read_name_));

    QVariantList items;
    for (std::size_t i = 0; i < m.items.size(); ++i) {
        const auto at = static_cast<qsizetype>(i);
        items.push_back(QVariantMap{
            {QStringLiteral("index"), static_cast<int>(i)},
            {QStringLiteral("name"), q(m.items[i].name)},
            {QStringLiteral("folder"), folder_path(m, m.items[i].folder)},
            {QStringLiteral("preview"), at < read_previews_.size() ? read_previews_[at] : QString()},
            {QStringLiteral("refusal"), q(read_->items[i].refusal)},
        });
    }
    out.insert(QStringLiteral("items"), items);

    const auto outputs = library_outputs(session_);
    const auto suggested = exchange::suggest_mapping(m.outputs, outputs);
    QVariantList rows;
    for (std::size_t i = 0; i < m.outputs.size(); ++i) {
        const auto& o = m.outputs[i];
        QVariantList choices;
        for (const auto at : exchange::outputs_that_fit(o, outputs)) {
            const auto& lib = outputs[at];
            choices.push_back(QVariantMap{
                {QStringLiteral("id"), q(lib.id)},
                {QStringLiteral("name"), q(lib.name)},
                {QStringLiteral("label"), tr("%1 · %2").arg(q(lib.name), size_text(lib.canvas))},
            });
        }
        rows.push_back(QVariantMap{
            {QStringLiteral("index"), static_cast<int>(i)},
            {QStringLiteral("id"), q(o.id)},
            {QStringLiteral("name"), q(o.name)},
            {QStringLiteral("size"), size_text(o.canvas)},
            {QStringLiteral("shape"), q(geom::canvas_aspect_label(o.canvas))},
            {QStringLiteral("choices"), choices},
            {QStringLiteral("suggested"), q(suggested[i])},
        });
    }
    out.insert(QStringLiteral("outputs"), rows);

    int pictures = 0;
    int videos = 0;
    qint64 bytes = 0;
    for (const auto& f : m.media) {
        (f.kind == canvas::MediaRefKind::Video ? videos : pictures) += 1;
        bytes += static_cast<qint64>(f.size);
    }
    out.insert(QStringLiteral("pictures"), pictures);
    out.insert(QStringLiteral("videos"), videos);
    out.insert(QStringLiteral("fonts"), static_cast<int>(m.fonts.size()));
    QStringList missing;
    if (m.media_not_included.size() > 3) {
        missing.push_back(tr("%n picture(s) or video(s) were not in the library it came from.", "",
                             static_cast<int>(m.media_not_included.size())));
    } else {
        for (const auto& t : m.media_not_included) {
            missing.push_back(t.empty() ? tr("A picture or video was not in the library it came from.")
                                        : tr("“%1” was not in the library it came from.").arg(q(t)));
        }
    }
    for (const auto& f : m.fonts_not_included) {
        missing.push_back(tr("The font “%1” was not in the library it came from.").arg(q(f)));
    }
    out.insert(QStringLiteral("notIncluded"), missing);

    if (read_->rundown) {
        const auto& r = *read_->rundown;
        QStringList notes;
        std::set<std::string> said;
        const auto& defs = session_.stack_defs();
        std::uint64_t loose_bytes = 0;
        int without_files = 0;
        for (const auto& row : r.rows) {
            if (!row.stack_id.empty() && said.insert("stack:" + row.stack_id).second) {
                const bool by_id = std::ranges::any_of(defs, [&](const auto& d) { return d.id == row.stack_id; });
                const bool by_name = std::ranges::any_of(defs, [&](const auto& d) {
                    return !row.stack_name.empty() && util::iequals(d.name, row.stack_name);
                });
                if (!by_id && !by_name) {
                    notes.push_back(tr("The stack “%1” is not in this library: its rows play on their own stack.")
                                        .arg(q(row.stack_name.empty() ? row.stack_id : row.stack_name)));
                }
            }
            if (row.kind == model::ContentKind::Live) {
                const auto source = model::live_source_from_item_data(row.data);
                if (!source.empty() && source.kind != model::k_live_kind_stream) {
                    notes.push_back(tr("“%1” is a source of the computer it came from: it plays here "
                                       "if this computer can see it.")
                                        .arg(q(source.name)));
                }
            }
            bool all_here = true;
            for (const auto& name : row.files) {
                const auto* e = read_->package ? read_->package->find(name) : nullptr;
                if (e == nullptr) {
                    all_here = false;
                } else if (said.insert("size:" + name).second) {
                    loose_bytes += e->size;
                }
            }
            if (!all_here || (kind_of(row.kind) && row.files.empty())) {
                ++without_files;
            }
        }
        if (without_files > 0) {
            notes.push_back(tr("%n row(s) come in without their files: they are not with this file.", "",
                               without_files));
        }
        bytes += static_cast<qint64>(loose_bytes);
        out.insert(QStringLiteral("service"), QVariantMap{
                                                  {QStringLiteral("name"), q(r.name)},
                                                  {QStringLiteral("rows"), static_cast<int>(r.rows.size())},
                                                  {QStringLiteral("notes"), notes},
                                              });
    }
    out.insert(QStringLiteral("bytes"), bytes);
    out.insert(QStringLiteral("bytesText"), QString::fromStdString(media::format_file_size(bytes)));
    return out;
}

qint64 FreeformImportController::importRead(const QVariantMap& choices)
try {
    if (busy_) {
        return refuse_import(tr("An import is already under way."));
    }
    if (!read_) {
        return refuse_import(tr("Choose a file to import first."));
    }
    if (const auto why = why_not_here(); !why.isEmpty()) {
        return refuse_import(why);
    }
    if (read_library_ != library_key()) {
        discardRead();
        return refuse_import(tr("The library changed after the file was read. Choose it again."));
    }
    const auto& m = read_->manifest;
    const auto outputs = library_outputs(session_);

    auto plan = std::make_shared<Extracted>();
    plan->file = read_;
    plan->library = read_library_;
    plan->media_root = open_library_.media_root();
    plan->add_items = choices.value(QStringLiteral("addItemsToLibrary"), true).toBool();
    plan->link_copies = link_copies_;
    plan->add_service = read_->rundown && choices.value(QStringLiteral("addService"), true).toBool();
    plan->folder_name = util::trim(choices.value(QStringLiteral("folderName")).toString().toStdString());
    if (!plan->add_items && !plan->add_service) {
        return refuse_import(tr("Choose to add the items, the service, or both."));
    }

    std::set<std::size_t> chosen;
    for (const auto& v : choices.value(QStringLiteral("items")).toList()) {
        const auto i = v.toInt();
        if (i >= 0 && static_cast<std::size_t>(i) < m.items.size()
            && read_->items[static_cast<std::size_t>(i)].document) {
            chosen.insert(static_cast<std::size_t>(i));
        }
    }
    // Where the decks go matters only when there are items to land.
    exchange::OutputMapping mapping;
    for (const auto& v : choices.value(QStringLiteral("mapping")).toList()) {
        mapping.push_back(v.toString().toStdString());
    }
    if (!chosen.empty()) {
        if (const auto why = exchange::mapping_refusal(m.outputs, outputs, mapping); !why.empty()) {
            return refuse_import(q(why));
        }
    }
    // The service's fades go where the decks would: each file output's to
    // the library output chosen for it, or suggested when none were chosen.
    if (plan->add_service) {
        const auto to_output = mapping.size() == m.outputs.size()
                                    ? mapping
                                    : exchange::suggest_mapping(m.outputs, outputs);
        std::map<std::string, std::string, std::less<>> to;
        for (std::size_t i = 0; i < m.outputs.size(); ++i) {
            const bool known = std::ranges::any_of(
                outputs, [&](const exchange::LibraryOutput& o) { return o.id == to_output[i]; });
            if (known) {
                to.emplace(m.outputs[i].id, to_output[i]);
            }
        }
        plan->audio_fades = model::rekey_service_audio_fades(read_->rundown->audio_fades, to);
    }

    // Each item chosen, landed on the outputs chosen; its files stay named
    // by entry until they are the library's.
    std::map<std::string, std::string, std::less<>> entries;
    for (const auto& f : m.media) {
        entries.emplace(f.entry, f.entry);
    }
    std::set<std::string> families;
    std::set<std::string> named;
    std::set<std::string> said;  // items already named in a note
    for (const auto i : chosen) {
        // Only items that read are chosen (above).
        const auto& document = read_->items[i].document;
        if (!document) {
            continue;
        }
        auto adapted = exchange::adapt_document(*document, m.outputs, outputs, mapping, entries);
        if (!adapted.document) {
            plan->notes.push_back(tr("“%1” was left out. %2").arg(q(m.items[i].name), q(adapted.refusal)));
            said.insert(m.items[i].entry);
            continue;
        }
        if (adapted.document->name.empty()) {
            adapted.document->name = m.items[i].name;
        }
        for (const auto& e : exchange::entries_named(*adapted.document)) {
            named.insert(e);
        }
        for (const auto& f : db::font_families_named_in(adapted.document->to_json())) {
            families.insert(f);
        }
        plan->item_of_entry.emplace(m.items[i].entry, plan->items.size());
        plan->items.push_back({i, std::move(*adapted.document)});
    }
    if (plan->add_service && read_->rundown) {
        for (const auto& row : read_->rundown->rows) {
            if (!row.item.empty() && !plan->item_of_entry.contains(row.item) && !said.contains(row.item)) {
                plan->notes.push_back(tr("The row “%1” was left out: its item is not imported.").arg(q(row.title)));
            }
        }
    }
    if (plan->items.empty() && !plan->add_service) {
        return refuse_import(plan->notes.isEmpty() ? tr("Choose at least one item to import.")
                                                   : plan->notes.join(QStringLiteral("\n")));
    }

    // The files the items still name, and the service's own.
    for (const auto& f : m.media) {
        if (!named.contains(f.entry)) {
            continue;
        }
        const auto kind = kind_of(f.kind);
        const std::string title = !f.title.empty() ? f.title
                                  : kind == db::MediaKind::Video ? std::string("Imported video")
                                                                 : std::string("Imported picture");
        if (!db::is_media_filename(kind, f.entry)) {
            plan->notes.push_back(tr("“%1” is not a kind of file the library takes, so it is left out.").arg(q(title)));
        } else if (f.size > db::max_import_bytes(kind)) {
            plan->notes.push_back(tr("“%1” is larger than the library takes, so it is left out.").arg(q(title)));
        } else {
            plan->needs.push_back({f.entry, false, kind, title, f.size});
        }
    }
    if (plan->add_service && read_->rundown && read_->package) {
        std::set<std::string> loose;
        for (const auto& row : read_->rundown->rows) {
            const auto kind = kind_of(row.kind);
            if (!kind) {
                continue;
            }
            for (const auto& name : row.files) {
                const auto* e = read_->package->find(name);
                if (e == nullptr || !loose.insert(name).second) {
                    continue;
                }
                const auto leaf = fs::path(name).filename().string();
                if (!db::is_media_filename(*kind, leaf)) {
                    plan->notes.push_back(
                        tr("“%1” is not a kind of file the library takes, so it is left out.").arg(q(leaf)));
                } else if (e->size > db::max_import_bytes(*kind)) {
                    plan->notes.push_back(tr("“%1” is larger than the library takes, so it is left out.").arg(q(leaf)));
                } else {
                    plan->needs.push_back({name, true, *kind, loose_title(name), e->size});
                }
            }
        }
    }

    auto* db = open_library_.database();
    {
        db::FontRepository fonts(*db);
        std::vector<std::string> kept;
        plan->fonts = exchange::fonts_to_take(m, families, fonts.list_all(), kept);
        for (const auto& k : kept) {
            plan->notes.push_back(tr("The library's own font “%1” is kept.").arg(q(k)));
        }
    }
    if (auto* repo = media_.media_repo()) {
        for (const auto kind : db::k_media_kinds) {
            auto& names = plan->library_files[kind];
            for (const auto& file : repo->list_files(kind, false)) {
                names.push_back(file.filename);
            }
        }
    }
    if (!plan->fonts.empty()) {
        plan->font_dir = std::make_shared<QTemporaryDir>();
        if (!plan->font_dir->isValid()) {
            return refuse_import(tr("There is nowhere to unpack the file's fonts."));
        }
    }

    const qint64 id = ++last_request_id_;
    set_busy(true);
    pool_.start([this, id, plan, cancelled = cancelled_] {
        auto last = std::chrono::steady_clock::now() - k_progress_interval;
        const auto report = [this, &last](double fraction) {
            const auto now = std::chrono::steady_clock::now();
            if (fraction < 1.0 && now - last < k_progress_interval) {
                return;
            }
            last = now;
            QMetaObject::invokeMethod(this, [this, fraction] { set_progress(fraction); }, Qt::QueuedConnection);
        };
        try {
            extract_files(*plan, *cancelled, report);
        } catch (const std::exception& ex) {
            qCWarning(lcImport) << "unpacking" << ex.what();
            plan->error = tr("The file could not be unpacked.");
        }
        if (cancelled->load()) {
            plan->stopped = true;
        }
        if (plan->stopped || !plan->error.isEmpty()) {
            plan->discard_staged();
        }
        QMetaObject::invokeMethod(
            this, [this, id, plan, cancelled] { commit(id, plan, cancelled); }, Qt::QueuedConnection);
    });
    return id;
} catch (const std::exception& ex) {
    return refuse_import(report_entry_error(__func__, ex));
}

}  // namespace seventhslide::app
