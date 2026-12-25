#include "seventhslide/db/sync_columns.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace seventhslide::db {
namespace {

ColumnKind kind_of(std::string_view table, const TableColumn& column)
{
    if (column.type == "TEXT") {
        return ColumnKind::Text;
    }
    if (column.type == "INTEGER") {
        return ColumnKind::Integer;
    }
    if (column.type == "REAL") {
        return ColumnKind::Real;
    }
    throw std::logic_error("Sync carries no " + column.type + ": " + std::string(table) + "." + column.name);
}

SyncColumn sync_column(std::string_view table, const TableColumn& column)
{
    return {column.name, kind_of(table, column), !column.not_null};
}

SyncPartColumns read_part_columns(Database& db, const SyncPart& part)
{
    SyncPartColumns out;
    const auto& all = db.table_columns(part.table);
    // Of a record that is not there: no rows, but the columns they would have.
    const auto none = RecordRows(db).read_part(part, "");
    for (const auto& name : none.at("columns")) {
        out.columns.push_back(
            sync_column(part.table, *std::ranges::find(all, name.get<std::string>(), &TableColumn::name)));
    }
    std::map<std::string, std::vector<std::size_t>> by_index;
    auto q = exec(db,
                  QStringLiteral("SELECT list.name, info.name FROM pragma_index_list(?) AS list "
                                 "JOIN pragma_index_info(list.name) AS info WHERE list.\"unique\""),
                  {sql_text(part.table)}, "read a table's unique columns");
    while (q.next()) {
        const auto name = q.value(1).toString().toStdString();
        if (name == part.owner_column) {
            continue;
        }
        const auto column = std::ranges::find(out.columns, name, &SyncColumn::name);
        if (column == out.columns.end()) {
            throw std::logic_error("A unique column no document lists: " + std::string(part.table) + "." + name);
        }
        by_index[q.value(0).toString().toStdString()].push_back(
            static_cast<std::size_t>(std::distance(out.columns.begin(), column)));
    }
    for (auto& [index, columns] : by_index) {
        out.unique.push_back(std::move(columns));
    }
    return out;
}

SyncColumns read_columns()
{
    auto db = Database::open_memory();
    ensure_schema(db);
    SyncColumns out;
    for (const auto table : record_tables_in_order()) {
        auto& fields = out.fields[std::string(table)];
        const auto held = record_fields(db, table);
        for (const auto& column : db.table_columns(table)) {
            if (held.contains(column.name)) {
                fields.emplace(column.name, sync_column(table, column));
            }
        }
    }
    for (const auto& part : k_sync_parts) {
        out.parts.emplace(part.table, read_part_columns(db, part));
    }
    return out;
}

}  // namespace

const SyncColumns& sync_columns()
{
    static const SyncColumns columns = read_columns();
    return columns;
}

}  // namespace seventhslide::db
