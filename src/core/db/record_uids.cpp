#include "seventhslide/db/record_uids.hpp"

#include "seventhslide/db/query.hpp"

#include <QSqlQuery>
#include <QVariant>

#include <utility>

namespace seventhslide::db {

std::optional<std::string> RecordUids::uid_of(std::string_view table, std::int64_t id)
{
    auto& q = statement(uid_of_, table, "SELECT uid FROM %1 WHERE id = ?", "find a record's uid");
    exec(q, {sql_id(id)}, "find a record's uid");
    auto out = q.next() ? std::optional(row_text(q, 0)) : std::nullopt;
    q.finish();
    return out;
}

std::optional<std::int64_t> RecordUids::id_of(std::string_view table, std::string_view uid)
{
    auto& q = statement(id_of_, table, "SELECT id FROM %1 WHERE uid = ?", "find a record by uid");
    exec(q, {sql_text(uid)}, "find a record by uid");
    auto out = q.next() ? std::optional(row_id(q)) : std::nullopt;
    q.finish();
    return out;
}

QSqlQuery& RecordUids::statement(Statements& kept, std::string_view table, const char* sql,
                                 std::string_view context)
{
    if (const auto it = kept.find(table); it != kept.end()) {
        return it->second;
    }
    auto q = prepare(db_, QString::fromLatin1(sql).arg(sql_name(table)), context);
    return kept.emplace(std::string(table), std::move(q)).first->second;
}

}  // namespace seventhslide::db
