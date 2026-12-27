#pragma once

// Helpers every repository needs: running a statement, binding values,
// reading rows, and turning a failed QSqlQuery into an exception.

#include "seventhslide/db/database.hpp"

#include <QSqlError>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// An id as a bind value; NULL for an optional one that is absent.
[[nodiscard]] inline QVariant sql_id(std::optional<std::int64_t> id)
{
    return id ? QVariant(static_cast<qint64>(*id)) : QVariant();
}

/// UTF-8 text as a bind value.
[[nodiscard]] inline QString sql_text(std::string_view text)
{
    return QString::fromUtf8(text);
}

/// ``sql`` with ``table``, a name from the code, for ``%1``.
[[nodiscard]] inline QString in_table(std::string_view table, const char* sql)
{
    return QString::fromLatin1(sql).arg(sql_text(table));
}

/// ``"name"``: a table's or a column's name, quoted for SQL.
[[nodiscard]] inline QString sql_name(std::string_view name)
{
    return QLatin1Char('"') + QString::fromUtf8(name) + QLatin1Char('"');
}

/// Throw a DatabaseError: the driver's message, prefixed by what was being
/// attempted.
[[noreturn]] inline void throw_query(const QSqlQuery& q, std::string_view context)
{
    throw DatabaseError(q.lastError(), context);
}

/// ``sql`` prepared on ``db``, for a statement run several times (see the
/// ``exec`` that takes a query). Throws when it does not compile.
/// ``forward_only``: Qt keeps none of the rows read (``prepare_forward_only``).
[[nodiscard]] inline QSqlQuery prepare(Database& db, const QString& sql, std::string_view context,
                                       bool forward_only = false)
{
    db.count_prepared();
    QSqlQuery q(db.handle());
    q.setForwardOnly(forward_only);
    if (!q.prepare(sql)) {
        throw_query(q, std::string("prepare ") + std::string(context));
    }
    return q;
}

/// As ``prepare``, for rows read once, in order: Qt keeps none of those
/// read, so a table of any size is read in little memory.
[[nodiscard]] inline QSqlQuery prepare_forward_only(Database& db, const QString& sql, std::string_view context)
{
    return prepare(db, sql, context, true);
}

/// Run the prepared ``q`` with ``binds`` for its ``?`` placeholders, in order.
/// Throws with ``context`` when it fails.
inline void exec(QSqlQuery& q, std::initializer_list<QVariant> binds, std::string_view context)
{
    int i = 0;
    for (const auto& value : binds) {
        q.bindValue(i++, value);
    }
    if (!q.exec()) {
        throw_query(q, context);
    }
}

/// Prepare ``sql`` on ``db`` and run it with ``binds``: the one-statement
/// case. Returns the query, before its first row, for the caller to read
/// rows, ``numRowsAffected`` or ``lastInsertId`` from. Throws with
/// ``context`` when either step fails.
inline QSqlQuery exec(Database& db,
                      const QString& sql,
                      std::initializer_list<QVariant> binds,
                      std::string_view context)
{
    auto q = prepare(db, sql, context);
    exec(q, binds, context);
    return q;
}

/// Delete the row ``id`` of ``table``, a name from the code. Whether there was
/// one.
inline bool delete_row(Database& db, std::string_view table, std::int64_t id, std::string_view context)
{
    const auto q = exec(db, in_table(table, "DELETE FROM %1 WHERE id = ?"), {sql_id(id)}, context);
    return q.numRowsAffected() > 0;
}

/// Each row ``q`` has left, as ``read(q)`` reads it.
template <class Read>
[[nodiscard]] auto rows_of(QSqlQuery& q, Read read)
{
    std::vector<decltype(read(q))> out;
    while (q.next()) {
        out.push_back(read(q));
    }
    return out;
}

/// The first row of ``exec``'s result, handed straight in, as ``read(q)`` reads
/// it; nullopt when there is none.
template <class Read>
[[nodiscard]] auto first_row(QSqlQuery q, Read read) -> std::optional<decltype(read(q))>
{
    if (!q.next()) {
        return std::nullopt;
    }
    return read(q);
}

/// The id a row starts with.
[[nodiscard]] inline std::int64_t row_id(const QSqlQuery& row)
{
    return row.value(0).toLongLong();
}

/// A column as UTF-8 text; empty for NULL.
[[nodiscard]] inline std::string row_text(const QSqlQuery& row, int column)
{
    return row.value(column).toString().toStdString();
}

/// ``(1,2,3)`` for an SQL ``IN`` list. Integers straight from the database,
/// so there is nothing to escape.
[[nodiscard]] inline QString id_in_list(const std::vector<std::int64_t>& ids)
{
    QStringList parts;
    for (const auto id : ids) {
        parts.push_back(QString::number(static_cast<qlonglong>(id)));
    }
    return QLatin1Char('(') + parts.join(QLatin1Char(',')) + QLatin1Char(')');
}

}  // namespace seventhslide::db
