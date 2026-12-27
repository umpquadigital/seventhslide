#include "folder_library.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"

#include <seventhslide/db/foldered_rows.hpp>
#include <seventhslide/db/search_text.hpp>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace seventhslide::app {

FolderLibrary::FolderLibrary(QObject* parent)
    : QObject(parent)
    , browser_model_(this)
{
}

void FolderLibrary::rebuild_browser()
{
    if (folders_.follow_folder()) {
        // ``folderId`` moved, and not every caller announces a change.
        emit changed();
    }
    if (!folders_.attached()) {
        browser_model_.set_entries({});
        return;
    }
    const db::SearchQuery query(folders_.query());
    std::vector<model::Folder> folders = folders_.children();
    std::erase_if(folders, [&](const model::Folder& f) {
        return !query.matches(std::string_view(f.name));
    });
    auto entries = folders_.folder_entries(folders);
    std::ranges::move(file_rows(query), std::back_inserter(entries));
    browser_model_.set_entries(std::move(entries), folders_.view());
}

QString FolderLibrary::move_items(const QVariantList& items, std::optional<std::int64_t> folder)
{
    const auto ids = parse_id_list(items);
    if (!ids) {
        return refusal::items_gone();
    }
    item_rows()->move_items(*ids, folder);
    return {};
}

bool FolderLibrary::reorder_items(std::optional<std::int64_t> folder,
                                  const std::vector<std::int64_t>& ids)
{
    item_rows()->reorder_items(folder, ids);
    return true;
}

bool FolderLibrary::changed_by(const char* entry, const std::function<bool()>& change)
{
    return guarded_change(*this, entry, change, [this] {
        rebuild_browser();
        announce();
    });
}

void FolderLibrary::setFolder(qint64 folder_id)
{
    changed_by(__func__, [&] { return folders_.enter(folder_id); });
}

void FolderLibrary::folderUp()
{
    changed_by(__func__, [&] { return folders_.up(); });
}

qint64 FolderLibrary::folderParentId()
try {
    return folders_.parent_id();
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return -1;
}

qint64 FolderLibrary::createFolder(const QString& name)
try {
    const auto id = folders_.create(name);
    if (id >= 0) {
        rebuild_browser();
        announce();
    }
    return id;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return -1;
}

QString FolderLibrary::renameFolder(qint64 folder_id, const QString& name)
try {
    auto error = folders_.rename(folder_id, name);
    if (error.isEmpty()) {
        rebuild_browser();
        announce();
    }
    return error;
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString FolderLibrary::deleteItems(const QVariantList& items, const QVariantList& folders)
try {
    if (!folders_.attached()) {
        return refusal::no_library();
    }
    const auto folder_ids = parse_id_list(folders);
    if (!folder_ids) {
        return refusal::folder_gone();
    }
    if (items.isEmpty() && folder_ids->empty()) {
        return {};
    }
    return delete_items(items, *folder_ids);
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

bool FolderLibrary::moveFolder(qint64 folder_id, qint64 new_parent_id)
{
    return changed_by(__func__, [&] { return folders_.move(folder_id, new_parent_id); });
}

QString FolderLibrary::moveItems(const QVariantList& items, qint64 folder_id)
try {
    if (!folders_.attached()) {
        return refusal::no_library();
    }
    const auto dest = optional_id(folder_id);
    if (dest && !folders_.contains(*dest)) {
        return refusal::folder_gone();
    }
    auto error = move_items(items, dest);
    if (error.isEmpty()) {
        rebuild_browser();
        announce();
    }
    return error;
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

bool FolderLibrary::reorderItems(qint64 folder_id, const QVariantList& ordered_ids)
{
    return changed_by(__func__, [&] {
        if (!folders_.attached()) {
            return false;
        }
        const auto ids = parse_id_list(ordered_ids);
        return ids && reorder_items(optional_id(folder_id), *ids);
    });
}

bool FolderLibrary::reorderFolders(qint64 parent_id, const QVariantList& ordered_folder_ids)
{
    return changed_by(__func__, [&] { return folders_.reorder(parent_id, ordered_folder_ids); });
}

void FolderLibrary::setSearch(const QString& query)
{
    changed_by(__func__, [&] { return folders_.set_search(query); });
}

} // namespace seventhslide::app
