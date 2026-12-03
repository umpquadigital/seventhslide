#include "seventhslide/db/sync_outbox.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_tables.hpp"

#include <QSqlQuery>

namespace seventhslide::db {
namespace {

/// The records of ``entries`` a mark on their folder covers (the header).
QString covered(std::string_view entries)
{
    return QStringLiteral("SELECT e.record_table, e.record_key FROM sync_outbox o "
                          "JOIN sync_shared f ON f.record_table = o.record_table AND f.record_key = o.record_key "
                          "AND f.document IS NOT NULL "
                          "JOIN sync_shared e ON e.record_table = '%1' AND e.record_key > o.record_key || '/' "
                          "AND e.record_key < o.record_key || '0' AND e.document IS NOT NULL "
                          "WHERE o.record_table = '%2' AND NOT EXISTS (SELECT 1 FROM %2 WHERE uid = o.record_key)")
        .arg(sql_text(entries), sql_text(folders_of(entries)));
}

/// Every mark, or ``only`` this table's.
QString marks_sql(std::string_view only = {})
{
    auto sql = QStringLiteral("SELECT record_table, record_key FROM sync_outbox");
    if (!only.empty()) {
        sql += QStringLiteral(" WHERE record_table = ?");
    }
    for (const auto& t : k_sync_tables) {
        if (is_folder_entry(t.table) && (only.empty() || t.table == only)) {
            sql += QStringLiteral(" UNION ") + covered(t.table);
        }
    }
    return sql;
}

/// The marks ``q`` reads: table, then key.
std::vector<MarkedRecord> marks_of(QSqlQuery& q)
{
    std::vector<MarkedRecord> out;
    while (q.next()) {
        out.push_back({q.value(0).toString().toStdString(), q.value(1).toString().toStdString()});
    }
    return out;
}

}  // namespace

std::vector<MarkedRecord> marked_records(Database& db)
{
    auto q = exec(db,
                  marks_sql() + QStringLiteral(" ORDER BY record_table, record_key"),
                  {}, "read the sync outbox");
    return marks_of(q);
}

std::vector<MarkedRecord> marked_records(Database& db, std::string_view table)
{
    auto q = exec(db,
                  marks_sql(table) + QStringLiteral(" ORDER BY record_key"), {sql_text(table)},
                  "read the sync outbox");
    return marks_of(q);
}

bool is_marked(Database& db, std::string_view table, std::string_view key)
{
    // A table marked as a whole is marked under "" too.
    auto q = exec(db,
                  QStringLiteral("SELECT 1 FROM sync_outbox WHERE record_table = ? "
                                 "AND (record_key = ? OR record_key = ?)"),
                  {sql_text(table), sql_text(key), sql_text(marked_whole(table) ? "" : key)}, "read the sync outbox");
    if (q.next()) {
        return true;
    }
    if (!is_folder_entry(table)) {
        return false;
    }
    auto by_folder = exec(db, QStringLiteral("SELECT 1 FROM (%1) WHERE record_key = ?").arg(covered(table)),
                          {sql_text(key)}, "read the sync outbox");
    return by_folder.next();
}

}  // namespace seventhslide::db
