#include "freeform_library_controller.hpp"


#include "entry_error.hpp"
#include "refusals.hpp"


#include "freeform_slide_render.hpp"
#include "freeform_thumb_cache.hpp"
#include "media_thumb_cache.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QCryptographicHash>
#include <QUrl>
#include <QVariantList>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

/// Bump when tiles are drawn in a way the document does not show.
constexpr int k_library_thumb_format = 2;

/// Stamp / URL identity so a canvas-aspect change invalidates square or stale thumbs.
[[nodiscard]] std::string library_thumb_identity(std::string_view preview_key, int canvas_w,
                                                 int canvas_h)
{
    return std::string(preview_key) + "@" + std::to_string(canvas_w) + "x"
           + std::to_string(canvas_h) + "/" + std::to_string(k_library_thumb_format);
}

/// The outputs' themes and the organization's name, for a thumbnail stamp: unlike
/// PreviewResources::theme_revision, which counts edits in this run, it is the
/// same text in every run while they are unchanged. It covers what each
/// output is drawn with (themes, defaults, canvas) and the theme priority.
[[nodiscard]] std::string theme_identity(const session::Session& session)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const auto& oc : session.outputs()) {
        hash.addData(QByteArray::fromStdString(oc.thumb_dict().dump()));
    }
    for (const auto& name : session.theme_priority()) {
        hash.addData(QByteArray::fromStdString(name + '\n'));
    }
    hash.addData(QByteArray::fromStdString(session.organization_name()));
    return hash.result().toHex().left(16).toStdString();
}

/// What a tile drawn without one of its pictures or fonts is stamped with in
/// place of the theme identity: a stamp no URL matches, so it is drawn again
/// when next asked for, and is kept once nothing is missing.
constexpr std::string_view k_drawn_without = "+missing";

/// ``k`` is the item's stamp key and ``t`` the theme identity: the provider
/// checks the disk thumb's stamp against both, and its fonts against how they
/// are drawn now, before serving it. ``p`` asks again once a picture arrives
/// (``PreviewResources::pictures_revision``), and ``f`` once the library's
/// fonts change (``fonts::FontRegistry::library_revision``).
[[nodiscard]] QString browser_thumb_url(const std::vector<model::OutputConfig>& outputs,
                                        std::string_view themes, int pictures,
                                        std::uint64_t fonts, std::int64_t freeform_id,
                                        std::string_view output_id, std::string_view preview_key)
{
    if (preview_key.empty() || freeform_id < 0) {
        return {};
    }
    const auto [cw, ch] = model::output_canvas(outputs, output_id);
    const auto key = library_thumb_identity(preview_key, cw, ch);
    const auto encode = [](std::string_view s) {
        return QString::fromUtf8(QUrl::toPercentEncoding(QString::fromUtf8(s)));
    };
    // In one pass: a second arg() would take the "%40" an encoded "@" leaves
    // for a place marker.
    return QStringLiteral("image://freeformthumb/%1?k=%2&t=%3&p=%4&f=%5")
        .arg(QString::number(freeform_id), encode(key), encode(themes), QString::number(pictures),
             QString::number(fonts));
}

/// The first slide of ``doc`` as ``oc`` paints it, ready to paint, in the
/// shape of the output's canvas and as large as the largest tile stored;
/// nothing when it has no slides. Lays out that output only, from what it is
/// given: any thread.
[[nodiscard]] std::optional<render::StillPaint> freeform_document_still(
    const freeform::Document& doc,
    const model::OutputConfig& oc,
    const std::vector<std::string>& theme_priority,
    std::string_view organization_name,
    PreviewResources& previews)
{
    const auto build = build_freeform_slides(doc, {oc}, theme_priority, organization_name, previews);
    if (build.outputs.empty()) {
        return std::nullopt;
    }
    const build::OutputRuntime& rt = build.outputs.front();
    if (rt.slide_count() <= 0) {
        return std::nullopt;
    }
    const auto canvas = model::output_canvas(oc);
    const QSize size =
        QSize(canvas.width, canvas.height)
            .scaled(k_media_thumb_tier_lg, k_media_thumb_tier_lg, Qt::KeepAspectRatio)
            .expandedTo(QSize(1, 1));
    return freeform_slide_still(rt, canvas, 0, size, previews);
}

}  // namespace

FreeformLibraryController::FreeformLibraryController(OpenLibrary& library,
                                                     const session::Session& show,
                                                     PreviewResources& previews,
                                                     LiveDocuments live_documents,
                                                     OpenItem open_item,
                                                     QObject* parent)
    : FolderLibrary(parent)
    , library_(library)
    , show_(show)
    , previews_(previews)
    , live_documents_(std::move(live_documents))
    , open_item_(std::move(open_item))
{
}

std::optional<freeform::Document> FreeformLibraryController::load_freeform_document(std::int64_t id)
{
    if (!repo_ || id < 0) {
        return std::nullopt;
    }
    const auto item = repo_->get_item(id);
    if (!item) {
        return std::nullopt;
    }
    auto doc = freeform::load_document(item->document, item->name);
    if (!doc) {
        // Opening and playing both come here; say why nothing happens.
        emit errorOccurred(tr("Cannot open \"%1\". %2")
                               .arg(QString::fromStdString(item->name),
                                    QString::fromStdString(
                                        freeform::document_refusal(item->document))));
    }
    return doc;
}

QString FreeformLibraryController::commit_freeform_document(std::int64_t id,
                                                            const freeform::Document& doc)
try {
    if (!repo_) {
        return refusal::no_library();
    }
    // Its files first, as copying them may take a while.
    auto owned = doc;
    own_files(owned, freeform_media_owner(id));
    db::Transaction tx(*library_.database());
    auto item = repo_->get_item(id);
    if (!item) {
        return refusal::freeform_gone();
    }
    item->name = model::freeform_name_or_untitled(doc.name);
    item->document = owned.to_json();
    repo_->update_item(*item);
    tx.commit();
    rebuild_browser();
    // Stacks playing this library item show the saved version in place. The
    // saved item is never sent anywhere it was not already live, and rundown
    // rows keep their own snapshot.
    emit documentSaved(id, owned);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

std::optional<session::LiveFreeformContent> FreeformLibraryController::live_content(std::int64_t id)
{
    auto document = load_freeform_document(id);
    if (!document) {
        return std::nullopt;
    }
    return live_content(id, std::move(*document));
}

session::LiveFreeformContent FreeformLibraryController::live_content(std::int64_t id,
                                                                     freeform::Document document)
{
    document.name = model::freeform_name_or_untitled(std::move(document.name));
    session::LiveFreeformContent live;
    live.name = document.name;
    live.document = std::move(document);
    live.library_id = id;
    return live;
}

qint64 FreeformLibraryController::add_document(freeform::Document doc, std::string owner,
                                               std::optional<std::int64_t> folder)
{
    if (!repo_) {
        return -1;
    }
    model::FreeformItem item;
    item.name = model::freeform_name_or_untitled(doc.name);
    item.folder_id = folder;
    if (owner.empty()) {
        owner = freeform::new_own_media_owner();
    }
    freeform::normalize(doc);
    own_files(doc, owner);
    item.document = doc.to_json();
    const auto id = repo_->create_item(item, owner);
    rebuild_browser();
    return static_cast<qint64>(id);
}

std::string FreeformLibraryController::freeform_media_owner(std::int64_t id)
{
    if (!repo_ || id < 0) {
        return {};
    }
    const auto item = repo_->get_item(id);
    return item ? item->uid : std::string();
}

std::optional<std::int64_t> FreeformLibraryController::freeform_item_id(std::string_view uid)
{
    auto* db = library_.database();
    return db != nullptr ? db::record_id(*db, "freeform_items", uid) : std::nullopt;
}

void FreeformLibraryController::freeform_document_closed(std::int64_t id)
try {
    if (const auto owner = freeform_media_owner(id); !owner.empty()) {
        prune_own_media({owner});
    }
} catch (const std::exception& ex) {
    // Only tidying: what stays is taken at the next opening.
    qWarning("SeventhSlide: could not tidy a Freeform item's files: %s", ex.what());
}

void FreeformLibraryController::own_files(freeform::Document& doc, const std::string& owner)
{
    const auto root = library_.media_root();
    auto* db = library_.database();
    if (root.empty() || db == nullptr || owner.empty()) {
        return;
    }
    db::MediaRepository media(*db);
    const auto title_of = [&media](std::string_view ref, canvas::MediaRefKind kind) -> std::string {
        if (ref.starts_with(theme::k_theme_bg_url_prefix)) {
            return "Background";
        }
        const auto file = media.get_file(db::media_kind_of(kind), model::media_basename(ref));
        return file ? file->title() : std::string();
    };
    const int failed = freeform::take_own_media(doc, owner, root, title_of);
    if (failed > 0) {
        emit errorOccurred(tr("%n picture(s) or video(s) could not be copied into the Freeform "
                              "item; it still shows them from where they were.",
                              nullptr, failed));
    }
}

void FreeformLibraryController::prune_own_media(const std::vector<std::string>& owners)
{
    const auto root = library_.media_root();
    auto* db = library_.database();
    if (root.empty() || db == nullptr || library_.read_only() || library_.beside_another()) {
        return;
    }
    std::vector<std::string> which = owners;
    if (which.empty()) {
        std::error_code ec;
        const auto dir = root / std::string(model::k_freeform_media_subdir);
        for (auto it = std::filesystem::directory_iterator(dir, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            std::error_code dir_ec;
            if (it->is_directory(dir_ec)) {
                which.push_back(it->path().filename().string());
            }
        }
    }
    if (which.empty()) {
        return;
    }
    auto named = db::own_media_named(*db);
    // What a stack shows is named too: an item deleted while it is live keeps
    // its files until it leaves the screen (and goes at the next opening).
    for (const auto& doc : live_documents_()) {
        freeform::note_own_media(doc, named);
    }
    for (const auto& owner : which) {
        freeform::remove_unnamed_own_media(root, owner, named);
    }
}

void FreeformLibraryController::attach(db::Database& db)
{
    repo_ = std::make_unique<db::FreeformRepository>(db);
    attach_folders(repo_->folders());
}

void FreeformLibraryController::detach()
{
    repo_.reset();
    detach_folders();
    emit changed();
}

qint64 FreeformLibraryController::createFreeform(const QString& name)
try {
    std::vector<std::string> outputs;
    for (const auto& oc : show_.outputs()) {
        outputs.push_back(oc.id);
    }
    const auto item_name = model::freeform_name_or_untitled(name.trimmed().toStdString());
    return add_document(freeform::make_document(item_name, outputs), {}, folder());
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return -1;
}

qint64 FreeformLibraryController::duplicateItem(qint64 freeform_id)
try {
    if (!repo_ || freeform_id < 0) {
        return -1;
    }
    auto copy = repo_->get_item(freeform_id);
    if (!copy) {
        return -1;
    }
    copy->name = model::freeform_name_or_untitled(std::move(copy->name)) + " copy";
    // A copy owns copies of the files, so either can change on its own.
    const auto owner = freeform::new_own_media_owner();
    if (auto doc = freeform::load_document(copy->document, copy->name)) {
        doc->name = copy->name;
        own_files(*doc, owner);
        copy->document = doc->to_json();
    }
    const auto id = repo_->create_item(*copy, owner);
    rebuild_browser();
    return static_cast<qint64>(id);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return -1;
}

QString FreeformLibraryController::rename_item(qint64 freeform_id, const QString& name)
try {
    if (!repo_) {
        return refusal::no_library();
    }
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal::name_required();
    }
    const auto renamed = model::freeform_name_or_untitled(trimmed.toStdString());
    // An item with no document yet takes the row's name.
    const auto has_document = [](const model::FreeformItem& item) {
        return item.document.is_object() && !item.document.empty();
    };
    // The answer when nothing is to be written: why not, or empty for an
    // item that has the name.
    const auto settled = [&](const model::FreeformItem& item) -> std::optional<QString> {
        if (item.uid == open_item_()) {
            return tr("That Freeform item is open in the slide editor on the computer. Close it there first.");
        }
        if (const auto why = freeform::document_refusal(item.document); !why.empty()) {
            return tr("Cannot rename \"%1\". %2")
                .arg(QString::fromStdString(item.name), QString::fromStdString(why));
        }
        const bool named = item.name == renamed
                           && (!has_document(item) || json::str_or(item.document, "name") == renamed);
        return named ? std::optional(QString()) : std::nullopt;
    };
    const auto before = repo_->get_item(freeform_id);
    if (!before) {
        return refusal::freeform_gone();
    }
    if (const auto answer = settled(*before)) {
        return *answer;
    }
    db::Transaction tx(*library_.database());
    auto item = repo_->get_item(freeform_id);
    if (!item) {
        return refusal::freeform_gone();
    }
    if (const auto answer = settled(*item)) {
        return *answer;
    }
    item->name = renamed;
    if (has_document(*item)) {
        item->document["name"] = renamed;
    }
    repo_->update_item(*item);
    tx.commit();
    rebuild_browser();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

std::vector<MediaBrowserEntry> FreeformLibraryController::file_rows(const db::SearchQuery& query)
{
    ++browser_builds_;
    std::vector<MediaBrowserEntry> entries;
    const auto themes = theme_identity(show_);
    const auto fonts = previews_.fonts().library_revision();
    for (const auto& item : repo_->list_browser_rows(folder())) {
        if (!query.matches(std::string_view(item.name))) {
            continue;
        }
        MediaBrowserEntry e;
        e.id = item.id;
        e.name = item.name;
        // The URL only. The image provider renders the thumb when the browser
        // asks for it (see prepare_library_thumb).
        e.thumb_url = browser_thumb_url(show_.outputs(), themes, previews_.pictures_revision(),
                                        fonts, item.id, item.thumb_output_id, item.thumb_key)
                          .toStdString();
        entries.push_back(std::move(e));
    }
    return entries;
}

std::string FreeformLibraryController::thumbs_revision() const
{
    return theme_identity(show_) + '-' + std::to_string(previews_.pictures_revision()) + '-'
           + std::to_string(previews_.fonts().library_revision());
}

QString FreeformLibraryController::delete_items(const QVariantList& items,
                                                const std::vector<std::int64_t>& folders)
{
    const auto ids = parse_id_list(items);
    if (!ids) {
        return refusal::freeform_gone();
    }
    // The owners of the files the items took in (each item's uid).
    std::vector<std::string> owners;
    std::vector<std::int64_t> removed;
    {
        db::Transaction tx(*library_.database());
        for (const auto id : *ids) {
            auto owner = freeform_media_owner(id);
            // One already gone (deleted on another computer) is passed over.
            if (!repo_->remove_item(id)) {
                continue;
            }
            removed.push_back(id);
            owners.push_back(std::move(owner));
        }
        for (const auto folder_id : folders) {
            // The items in a folder go with it, and so do their files.
            for (const auto below : repo_->folders().subtree_ids(folder_id)) {
                for (auto& item : repo_->list_items_in_folder(below)) {
                    owners.push_back(std::move(item.uid));
                }
            }
            const auto in_tree = repo_->delete_folder_tree(folder_id);
            removed.insert(removed.end(), in_tree.begin(), in_tree.end());
        }
        // The editor could not save it any more, and its files would go.
        if (const auto edited = open_item_();
            !edited.empty() && std::ranges::find(owners, edited) != owners.end()) {
            return tr("A Freeform item you are deleting is open in the slide editor on the computer. "
                      "Close it there first.");
        }
        tx.commit();
    }
    if (removed.empty() && folders.empty()) {
        return refusal::freeform_gone();
    }
    for (const auto id : removed) {
        remove_freeform_thumbs(library_.media_root(), id);
    }
    // Their files go, but for those a service's copy of one still shows.
    std::erase(owners, std::string());
    if (!owners.empty()) {
        prune_own_media(owners);
    }
    rebuild_browser();
    return {};
}

std::optional<nlohmann::json> FreeformLibraryController::item_data(qint64 freeform_id) const
{
    if (const auto item = repo_ ? repo_->get_item(freeform_id) : std::nullopt) {
        return model::freeform_item_data(*item);
    }
    return std::nullopt;
}

std::vector<nlohmann::json> FreeformLibraryController::folder_items_data(qint64 folder_id) const
{
    std::vector<nlohmann::json> items;
    if (!repo_ || folder_id < 0) {
        return items;
    }
    for (const auto& item : repo_->list_items_in_folder(folder_id)) {
        items.push_back(model::freeform_item_data(item));
    }
    return items;
}

PreviewJob FreeformLibraryController::prepare_library_thumb(qint64 freeform_id, const QSize& size)
{
    const auto root = library_.media_root();
    const auto from_disk = [root, freeform_id, size](const QImage&) {
        return load_freeform_thumb_fitted(root, freeform_id, size);
    };

    if (!repo_) {
        return {.then = from_disk};
    }

    const auto item = repo_->get_item(freeform_id);
    if (!item) {
        return {};
    }
    const auto loaded = freeform::load_document(item->document, item->name);
    if (!loaded) {
        return {};
    }
    const auto& doc = *loaded;

    // The stamp says whether the slide on disk still matches the document, the
    // output canvas, the theme library and the fonts it names; a stale one is
    // made again (below) rather than on every library refresh.
    const auto ref = freeform::library_thumb_ref(doc);
    if (!ref) {
        return {.then = from_disk};
    }
    const auto [cw, ch] = model::output_canvas(show_.outputs(), ref->output_id);
    auto key = library_thumb_identity(ref->preview_key, cw, ch);
    auto themes = theme_identity(show_);
    if (freeform_thumb_fresh(root, freeform_id, key, themes, previews_.fonts())) {
        return {.then = from_disk};
    }
    // A deck for an output that is gone draws on the first output instead.
    const auto& outputs = show_.outputs();
    const auto* oc = model::find_output_by_id(outputs, ref->output_id);
    if (oc == nullptr && !outputs.empty()) {
        oc = &outputs.front();
    }
    if (oc == nullptr) {
        return {.then = from_disk};
    }
    // What its fonts are drawn with before it is laid out, and again once it
    // is painted: a font that came, went or would not load meanwhile, or a
    // face whose file is not here, marks it to be drawn again, as a missing
    // picture does.
    const auto output = oc->to_persist_dict();
    auto families = thumb_font_families({&item->document, &output});
    auto drawn = previews_.fonts().drawn_with(families);
    // Laid out and painted by whoever finishes the job, from copies. Stored
    // only if nothing else has stored a tile since this document was read:
    // one made from a later save holds the newer picture. With no slide
    // to show, whatever is on disk is served. A picture missing meanwhile (one
    // still on its way from another computer) marks the tile to be drawn
    // again; another preview missing one at the same moment only costs that.
    const auto misses_before = std::make_shared<std::uint64_t>(0);
    return {
        .lay_out = [doc = *loaded, oc = *oc, priority = show_.theme_priority(),
                    organization = show_.organization_name(), previews = &previews_, misses_before] {
            *misses_before = previews->image_cache()->misses();
            return freeform_document_still(doc, oc, priority, organization, *previews);
        },
        .then = [root, freeform_id, size, key = std::move(key), themes = std::move(themes),
                 families = std::move(families), drawn = std::move(drawn),
                 seen = freeform_thumb_stamp(root, freeform_id), previews = &previews_,
                 misses_before](QImage img) {
            if (!img.isNull()) {
                const bool whole = previews->image_cache()->misses() == *misses_before
                                   && drawn.files_here
                                   && previews->fonts().drawn_with(families).key == drawn.key;
                write_freeform_thumbs_unless_changed(
                    root, freeform_id, seen, key, whole ? themes : themes + std::string(k_drawn_without),
                    freeform_thumb_fonts(families, drawn.key), img);
            }
            return load_freeform_thumb_fitted(root, freeform_id, size);
        },
    };
}

} // namespace seventhslide::app
