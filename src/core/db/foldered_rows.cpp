#include "seventhslide/db/foldered_rows.hpp"

#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/query.hpp"

#include <QSqlQuery>
#include <QVariant>

namespace seventhslide::db {

FolderedRepository::FolderedRepository(Database& db, std::string_view table,
                                       std::string_view folder_table, std::string_view noun)
    : db_(db)
    , table_(table)
    , folder_table_(folder_table)
    , noun_(noun)
{
}

std::unordered_map<std::int64_t, int> FolderedRepository::folder_item_counts()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT folder_id, COUNT(*) FROM %1 "
                                 "WHERE folder_id IS NOT NULL GROUP BY folder_id")
                      .arg(sql_text(table_)),
                  {}, noun_ + " folder counts");
    std::unordered_map<std::int64_t, int> out;
    while (q.next()) {
        out[q.value(0).toLongLong()] = q.value(1).toInt();
    }
    return out;
}

bool FolderedRepository::move_item(std::int64_t id, std::optional<std::int64_t> folder_id)
{
    const auto sort_order = next_order(db_, {table_, "sort_order", "folder_id", folder_id});
    auto q = exec(db_,
                  QStringLiteral("UPDATE %1 SET folder_id = ?, sort_order = ? WHERE id = ?")
                      .arg(sql_text(table_)),
                  {sql_id(folder_id), static_cast<qint64>(sort_order), static_cast<qint64>(id)},
                  "move " + noun_);
    return q.numRowsAffected() > 0;
}

int FolderedRepository::move_items(const std::vector<std::int64_t>& ids,
                                   std::optional<std::int64_t> folder_id)
{
    Transaction tx(db_);
    NextOrder next(db_, {table_, "sort_order", "folder_id", folder_id});
    auto update = prepare(db_,
                          QStringLiteral("UPDATE %1 SET folder_id = ?, sort_order = ? WHERE id = ?")
                              .arg(sql_text(table_)),
                          "move " + noun_);
    int moved = 0;
    for (const auto id : ids) {
        exec(update, {sql_id(folder_id), static_cast<qint64>(next()), static_cast<qint64>(id)},
             "move " + noun_);
        moved += update.numRowsAffected() > 0 ? 1 : 0;
    }
    tx.commit();
    return moved;
}

void FolderedRepository::reorder_items(std::optional<std::int64_t> folder_id,
                                       const std::vector<std::int64_t>& ordered_ids)
{
    reorder_rows(db_, {table_, "sort_order", "folder_id", folder_id}, ordered_ids);
}

bool FolderedRepository::remove_item(std::int64_t id)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM %1 WHERE id = ?").arg(sql_text(table_)),
                  {static_cast<qint64>(id)}, "remove " + noun_);
    return q.numRowsAffected() > 0;
}

std::vector<std::int64_t> FolderedRepository::delete_folder_tree(std::int64_t id)
{
    auto tree = folders();
    Transaction tx(db_);
    const QString within = id_in_list(tree.subtree_ids(id));
    std::vector<std::int64_t> ids;
    {
        auto q = exec(db_,
                      QStringLiteral("SELECT id FROM %1 WHERE folder_id IN %2")
                          .arg(sql_text(table_), within),
                      {}, "list the " + noun_ + "s of a folder");
        while (q.next()) {
            ids.push_back(q.value(0).toLongLong());
        }
    }
    // Rows before folders: ``folder_id`` is ON DELETE SET NULL, so dropping
    // the folders first would strand their rows at the root.
    exec(db_, QStringLiteral("DELETE FROM %1 WHERE folder_id IN %2").arg(sql_text(table_), within),
         {}, "delete the " + noun_ + "s of a folder");
    (void)tree.remove(id);
    tx.commit();
    return ids;
}

FolderTree FolderedRepository::folders() const
{
    return FolderTree(db_, folder_table_);
}

}  // namespace seventhslide::db
