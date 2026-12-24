#include "web_library_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "media_thumb_cache.hpp"
#include "open_library.hpp"

#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/web_page.hpp>

#include <nlohmann/json.hpp>

#include <QVariant>

#include <cstddef>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

QVariantMap page_map(const model::WebPage& p)
{
    return {{QStringLiteral("id"), qml_id(p.id)},
            {QStringLiteral("name"), QString::fromStdString(p.name)},
            {QStringLiteral("url"), QString::fromStdString(p.url)},
            {QStringLiteral("width"), p.width},
            {QStringLiteral("height"), p.height},
            {QStringLiteral("zoom"), p.zoom}};
}

/// What savePage answers when it refuses: why, as its "error".
QVariantMap refused(const QString& why)
{
    return {{QStringLiteral("error"), why}};
}

} // namespace

WebLibraryController::WebLibraryController(const OpenLibrary& library, QObject* parent)
    : FolderLibrary(parent)
    , library_(library)
    , thumbs_([this]() -> std::filesystem::path {
        const auto& root = library_.media_root();
        return root.empty() || !repo_ ? std::filesystem::path() : media_thumbs_dir(root) / "web";
    })
{
    // One rebuild for however many thumbnails land before it runs.
    connect(&thumbs_, &WebThumbs::made, this, [this] {
        if (thumbs_posted_) {
            return;
        }
        thumbs_posted_ = true;
        QMetaObject::invokeMethod(
            this,
            [this] {
                thumbs_posted_ = false;
                rebuild_browser();
            },
            Qt::QueuedConnection);
    });
}

WebLibraryController::~WebLibraryController()
{
    // Renderers go before the session and library they were made for.
    thumbs_.stop();
}

void WebLibraryController::set_renderer_factory(const WebRendererFactory& factory)
{
    thumbs_.set_factory(factory);
}

void WebLibraryController::attach(db::Database& db)
{
    db_ = &db;
    repo_ = std::make_unique<db::WebPageRepository>(db);
    folders_.attach(repo_->folders());
    // Thumbnails of pages since deleted, here or on another computer.
    thumbs_.prune(repo_->all_items());
    rebuild_browser();
    emit changed();
}

void WebLibraryController::detach()
{
    thumbs_.stop();
    repo_.reset();
    db_ = nullptr;
    folders_.detach();
    browser_model_.set_entries({});
    emit changed();
}

std::unordered_map<std::int64_t, int> WebLibraryController::folder_item_counts()
{
    return repo_->folder_item_counts();
}

FolderLibrary::FileRows WebLibraryController::file_rows(const db::SearchQuery& query)
{
    const auto matches = [&](const std::string& text) {
        return query.matches(std::string_view(text));
    };
    std::vector<MediaBrowserEntry> entries;
    std::vector<model::WebPage> unthumbed;
    for (const auto& page : repo_->list_items_in_folder(folders_.folder())) {
        if (!page.id) {
            continue;
        }
        // A search finds a page by its address as well as its name.
        if (!matches(page.name) && !matches(page.url)) {
            continue;
        }
        MediaBrowserEntry e;
        e.kind = MediaBrowserEntry::Kind::File;
        e.id = *page.id;
        e.name = page.name;
        e.thumb_url = thumbs_.url_for(page).toStdString();
        if (e.thumb_url.empty()) {
            unthumbed.push_back(page);
        }
        entries.push_back(std::move(e));
    }
    return {.rows = std::move(entries),
            .then = [this, pages = std::move(unthumbed)] { thumbs_.want(pages); }};
}

QVariantMap WebLibraryController::page(qint64 page_id)
try {
    if (!repo_ || page_id < 0) {
        return {};
    }
    const auto p = repo_->get_item(page_id);
    const auto uid = db::RecordUids(*db_).uid_of("web_pages", page_id);
    if (!p || !uid) {
        return {};
    }
    auto out = page_map(*p);
    out.insert(QStringLiteral("uid"), QString::fromStdString(*uid));
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

qint64 WebLibraryController::pageIdFor(const QString& uid)
try {
    return db_ != nullptr ? db::RecordUids(*db_).id_of("web_pages", uid.toStdString()).value_or(0)
                          : 0;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return 0;
}

QString WebLibraryController::urlFromText(const QString& text) const
{
    const auto url = model::web_url_from_text(text.toStdString());
    return url ? QString::fromStdString(*url) : QString();
}

QVariantMap WebLibraryController::savePage(qint64 page_id, const QVariantMap& fields)
try {
    if (!repo_) {
        return refused(refusal::no_library());
    }
    const auto url = model::web_url_from_text(fields.value(QStringLiteral("url")).toString().toStdString());
    if (!url) {
        return refused(tr("That is not a web address a page can show."));
    }
    model::WebPage page;
    if (page_id >= 0) {
        const auto stored = repo_->get_item(page_id);
        if (!stored) {
            return refused(refusal::web_page_gone());
        }
        page = *stored;
    } else {
        const auto folder = fields.constFind(QStringLiteral("folderId"));
        page.folder_id = folder != fields.cend() ? optional_id(folder->toLongLong()) : folders_.folder();
    }
    page.name = fields.value(QStringLiteral("name")).toString().toStdString();
    page.url = *url;
    page.width = fields.value(QStringLiteral("width"), page.width).toInt();
    page.height = fields.value(QStringLiteral("height"), page.height).toInt();
    page.zoom = fields.value(QStringLiteral("zoom"), page.zoom).toDouble();
    if (page_id >= 0) {
        (void)repo_->update_item(page);
    } else {
        (void)repo_->create_item(page);
    }
    rebuild_browser();
    return {{QStringLiteral("id"), qml_id(page.id)}};
} catch (const std::exception& ex) {
    return refused(app::report_entry_error(__func__, ex));
}

std::optional<nlohmann::json> WebLibraryController::item_data(qint64 page_id) const
{
    if (!repo_ || page_id < 0) {
        return std::nullopt;
    }
    const auto page = repo_->get_item(page_id);
    if (!page) {
        return std::nullopt;
    }
    return model::web_item_data(*page);
}

std::vector<nlohmann::json> WebLibraryController::folder_items_data(qint64 folder_id) const
{
    std::vector<nlohmann::json> items;
    if (!repo_ || folder_id < 0) {
        return items;
    }
    for (const auto& page : repo_->list_items_in_folder(folder_id)) {
        items.push_back(model::web_item_data(page));
    }
    return items;
}

qint64 WebLibraryController::duplicateItem(qint64 page_id)
try {
    if (!repo_ || page_id < 0) {
        return -1;
    }
    auto copy = repo_->get_item(page_id);
    if (!copy) {
        return -1;
    }
    copy->id.reset();
    copy->name += " copy";
    const auto id = repo_->create_item(*copy);
    rebuild_browser();
    return static_cast<qint64>(id);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return -1;
}

QString WebLibraryController::delete_item(qint64 page_id)
{
    return deleteItems({page_id}, {});
}

QString WebLibraryController::delete_items(const QVariantList& items,
                                           const std::vector<std::int64_t>& folders)
{
    const auto ids = parse_id_list(items);
    if (!ids) {
        return refusal::web_page_gone();
    }
    std::size_t removed = 0;
    {
        db::Transaction tx(*db_);
        for (const auto id : *ids) {
            // One already gone (deleted on another computer) is passed over.
            if (repo_->remove_item(id)) {
                ++removed;
            }
        }
        for (const auto folder_id : folders) {
            (void)repo_->delete_folder_tree(folder_id);
        }
        tx.commit();
    }
    if (removed == 0 && folders.empty()) {
        return refusal::web_page_gone();
    }
    rebuild_browser();
    return {};
}

QString WebLibraryController::move_items(const QVariantList& items,
                                         std::optional<std::int64_t> folder)
{
    const auto ids = parse_id_list(items);
    if (!ids) {
        return refusal::items_gone();
    }
    (void)repo_->move_items(*ids, folder);
    return {};
}

bool WebLibraryController::reorder_items(std::optional<std::int64_t> folder,
                                         const std::vector<std::int64_t>& ids)
{
    repo_->reorder_items(folder, ids);
    return true;
}

} // namespace seventhslide::app
