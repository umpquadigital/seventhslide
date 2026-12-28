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

void FolderLibrary::attach_folders(db::FolderTree tree)
{
    detach_folders();
    // emplace: a FolderTree holds a reference, so it cannot be assigned.
    tree_.emplace(std::move(tree));
}

void FolderLibrary::detach_folders()
{
    tree_.reset();
    show_folder(std::nullopt);
    search_.clear();
}

bool FolderLibrary::has_folder(std::int64_t id) const
{
    return tree_ && tree_->get(id).has_value();
}

void FolderLibrary::show_folder(std::optional<std::int64_t> folder)
{
    folder_uid_ = tree_ && folder ? tree_->uid_of(*folder).value_or(std::string()) : std::string();
    folder_ = folder;
}

std::optional<std::int64_t> FolderLibrary::parent_folder() const
{
    const auto shown = tree_ && folder_ ? tree_->get(*folder_) : std::nullopt;
    return shown ? shown->parent_id : std::nullopt;
}

void FolderLibrary::rebuild_browser()
{
    if (folder_ && !has_folder(*folder_)) {
        // Gone, or a sync gave it another id; not every caller announces it.
        show_folder(tree_ ? tree_->id_of(folder_uid_) : std::nullopt);
        emit changed();
    }
    if (!tree_) {
        browser_model_.set_entries({});
        return;
    }
    const db::SearchQuery query(search_);
    std::vector<MediaBrowserEntry> entries;
    // ".." is navigation, not a match.
    if (folder_ && query.empty()) {
        entries.push_back({.kind = MediaBrowserEntry::Kind::Parent, .name = ".."});
    }
    for (const auto& f : tree_->children(folder_)) {
        if (query.matches(std::string_view(f.name))) {
            entries.push_back({.kind = MediaBrowserEntry::Kind::Folder, .id = f.id, .name = f.name});
        }
    }
    std::ranges::move(file_rows(query), std::back_inserter(entries));
    browser_model_.set_entries(std::move(entries),
                               QString::number(folderId()) + QLatin1Char('/') + query.typed());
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

QString FolderLibrary::place_item(const QVariant& item, std::optional<std::int64_t> folder,
                                  std::optional<int> at)
{
    const auto ids = parse_id_list({item});
    return ids && item_rows()->move_item(ids->front(), folder, at) ? QString() : refusal::items_gone();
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
        emit changed();
    });
}

void FolderLibrary::setFolder(qint64 folder_id)
{
    changed_by(__func__, [&] {
        const auto folder = optional_id(folder_id);
        if (folder && !has_folder(*folder)) {
            return false;
        }
        show_folder(folder);
        return true;
    });
}

void FolderLibrary::folderUp()
{
    changed_by(__func__, [&] {
        if (!folder_) {
            return false;
        }
        show_folder(parent_folder());
        return true;
    });
}

qint64 FolderLibrary::folderParentId()
try {
    return qml_id(parent_folder());
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return -1;
}

qint64 FolderLibrary::createFolder(const QString& name)
{
    const auto made = create_folder(name, folderId());
    if (const auto error = made.value(QStringLiteral("error")).toString(); !error.isEmpty()) {
        emit errorOccurred(error);
        return -1;
    }
    return made.value(QStringLiteral("id")).toLongLong();
}

QVariantMap FolderLibrary::create_folder(const QString& name, qint64 parent_id)
try {
    if (!tree_) {
        return refusal_map(refusal::no_library());
    }
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal_map(refusal::name_required());
    }
    const auto parent = optional_id(parent_id);
    if (parent && !has_folder(*parent)) {
        return refusal_map(refusal::folder_gone());
    }
    const auto id = tree_->create(trimmed.toStdString(), parent);
    rebuild_browser();
    emit changed();
    return {{QStringLiteral("id"), static_cast<qint64>(id)}};
} catch (const std::exception& ex) {
    return refusal_map(report_entry_error(__func__, ex));
}

QString FolderLibrary::renameFolder(qint64 folder_id, const QString& name)
try {
    if (!tree_) {
        return refusal::no_library();
    }
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal::name_required();
    }
    if (!tree_->rename(folder_id, trimmed.toStdString())) {
        return refusal::folder_gone();
    }
    rebuild_browser();
    emit changed();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString FolderLibrary::deleteItems(const QVariantList& items, const QVariantList& folders)
try {
    if (!tree_) {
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

QString FolderLibrary::moveFolder(qint64 folder_id, qint64 new_parent_id, int at)
try {
    if (!tree_) {
        return refusal::no_library();
    }
    const auto parent = optional_id(new_parent_id);
    if (!has_folder(folder_id) || (parent && !has_folder(*parent))) {
        return refusal::folder_gone();
    }
    if (!tree_->move(folder_id, parent, optional_index(at))) {
        return tr("A folder can’t go into itself, or into a folder inside it.");
    }
    rebuild_browser();
    emit changed();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString FolderLibrary::moveItems(const QVariantList& items, qint64 folder_id)
{
    return filed_by(__func__, folder_id, [&](auto folder) { return move_items(items, folder); });
}

QString FolderLibrary::move_item(const QVariant& item, qint64 folder_id, int at)
{
    return filed_by(__func__, folder_id,
                    [&](auto folder) { return place_item(item, folder, optional_index(at)); });
}

QString FolderLibrary::filed_by(const char* entry, qint64 folder_id,
                                const std::function<QString(std::optional<std::int64_t>)>& change)
try {
    if (!tree_) {
        return refusal::no_library();
    }
    const auto dest = optional_id(folder_id);
    if (dest && !has_folder(*dest)) {
        return refusal::folder_gone();
    }
    auto error = change(dest);
    if (error.isEmpty()) {
        rebuild_browser();
        emit changed();
    }
    return error;
} catch (const std::exception& ex) {
    return report_entry_error(entry, ex);
}

bool FolderLibrary::reorderItems(qint64 folder_id, const QVariantList& ordered_ids)
{
    return changed_by(__func__, [&] {
        if (!tree_) {
            return false;
        }
        const auto ids = parse_id_list(ordered_ids);
        return ids && reorder_items(optional_id(folder_id), *ids);
    });
}

bool FolderLibrary::reorderFolders(qint64 parent_id, const QVariantList& ordered_folder_ids)
{
    return changed_by(__func__, [&] {
        const auto ids = parse_id_list(ordered_folder_ids);
        if (!tree_ || !ids) {
            return false;
        }
        tree_->reorder_children(optional_id(parent_id), *ids);
        return true;
    });
}

void FolderLibrary::setSearch(const QString& query)
{
    changed_by(__func__, [&] {
        if (search_ == query) {
            return false;
        }
        search_ = query;
        return true;
    });
}

} // namespace seventhslide::app
