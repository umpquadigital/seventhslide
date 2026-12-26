#include "seventhslide/db/folder_tree.hpp"

#include "seventhslide/db/list_order.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/record_uids.hpp"

#include <algorithm>
#include <ranges>

namespace seventhslide::db {
namespace {

[[nodiscard]] model::Folder folder_from_row(const QSqlQuery& q)
{
    model::Folder f;
    f.id = row_id(q);
    f.name = row_text(q, 1);
    if (!q.value(2).isNull()) {
        f.parent_id = q.value(2).toLongLong();
    }
    return f;
}

}  // namespace

FolderTree::FolderTree(Database& db, std::string_view table)
    : db_(db)
    , table_(table)
{
}

std::int64_t FolderTree::create(std::string_view name, std::optional<std::int64_t> parent)
{
    const auto sort_order = next_order(db_, {table_, "sort_order", "parent_id", parent});
    exec(db_, in_table(table_, "INSERT INTO %1 (name, sort_order, parent_id) VALUES (?, ?, ?)"),
         {sql_text(name), static_cast<qint64>(sort_order), sql_id(parent)}, "create folder");
    return db_.last_insert_id();
}

bool FolderTree::rename(std::int64_t id, std::string_view name)
{
    auto q = exec(db_, in_table(table_, "UPDATE %1 SET name = ? WHERE id = ?"),
                  {sql_text(name), sql_id(id)}, "rename folder");
    return q.numRowsAffected() > 0;
}

bool FolderTree::move(std::int64_t id, std::optional<std::int64_t> parent)
{
    if (parent) {
        // A missing parent is refused here rather than by the foreign key,
        // which would throw.
        if (!get(*parent)) {
            return false;
        }
        // The subtree includes ``id`` itself, so this also refuses a self-parent.
        const auto subtree = subtree_ids(id);
        if (std::find(subtree.begin(), subtree.end(), *parent) != subtree.end()) {
            return false;
        }
    }
    const auto sort_order = next_order(db_, {table_, "sort_order", "parent_id", parent});
    auto q = exec(db_, in_table(table_, "UPDATE %1 SET parent_id = ?, sort_order = ? WHERE id = ?"),
                  {sql_id(parent), static_cast<qint64>(sort_order), sql_id(id)}, "move folder");
    return q.numRowsAffected() > 0;
}

void FolderTree::reorder_children(std::optional<std::int64_t> parent,
                                  const std::vector<std::int64_t>& ordered_ids)
{
    reorder_rows(db_, {table_, "sort_order", "parent_id", parent}, ordered_ids);
}

std::optional<model::Folder> FolderTree::get(std::int64_t id) const
{
    return first_row(
        exec(db_, in_table(table_, "SELECT id, name, parent_id FROM %1 WHERE id = ?"),
             {sql_id(id)}, "get folder"),
        folder_from_row);
}

std::optional<std::string> FolderTree::uid_of(std::int64_t id) const
{
    return RecordUids(db_).uid_of(table_, id);
}

std::optional<std::int64_t> FolderTree::id_of(std::string_view uid) const
{
    return RecordUids(db_).id_of(table_, uid);
}

std::vector<model::Folder> FolderTree::children(std::optional<std::int64_t> parent) const
{
    auto q = exec(db_,
                  in_table(table_, "SELECT id, name, parent_id FROM %1 "
                                   "WHERE parent_id IS ? ORDER BY sort_order ASC, uid ASC"),
                  {sql_id(parent)}, "list child folders");
    return rows_of(q, folder_from_row);
}

std::vector<std::int64_t> FolderTree::subtree_ids(std::int64_t id) const
{
    // UNION, not UNION ALL: a cycle, which move() refuses but an edited
    // database could hold, ends the walk.
    auto q = exec(db_,
                  in_table(table_, "WITH RECURSIVE tree(id) AS ("
                                   "  SELECT ?"
                                   "  UNION"
                                   "  SELECT f.id FROM %1 f JOIN tree ON f.parent_id = tree.id"
                                   ") SELECT id FROM tree"),
                  {sql_id(id)}, "folder descendants");
    return rows_of(q, row_id);
}

bool FolderTree::remove(std::int64_t id)
{
    // The lowest first: ``parent_id`` cascades no further than 1,000 folders down.
    Transaction tx(db_);
    auto drop = prepare(db_, in_table(table_, "DELETE FROM %1 WHERE id = ?"), "delete folder");
    bool removed = false;
    for (const auto folder : subtree_ids(id) | std::views::reverse) {
        exec(drop, {sql_id(folder)}, "delete folder");
        removed = removed || drop.numRowsAffected() > 0;
    }
    tx.commit();
    return removed;
}

}  // namespace seventhslide::db
