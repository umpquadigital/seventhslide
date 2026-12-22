#pragma once

// What the tests of the library share: a library of their own, in memory,
// and the uid a record has in one.

#include "test_qt_app.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/schema.hpp>

#include <QSqlQuery>
#include <QString>
#include <QVariant>

#include <cstdint>
#include <string>
#include <string_view>

namespace seventhslide::test {

/// A new library in memory, its schema made, and the Qt application it
/// needs. Each call is a library of its own.
[[nodiscard]] inline db::Database memory_library()
{
    ensure_qt_application();
    auto made = db::Database::open_memory();
    REQUIRE(db::ensure_schema(made));
    return made;
}

/// The uid of ``table``'s record ``id`` in ``db``, read with a query of its
/// own. The record must be there.
[[nodiscard]] inline std::string record_uid(db::Database& db, std::string_view table,
                                            std::int64_t id)
{
    const QString sql = QStringLiteral("SELECT uid FROM %1 WHERE id = ?").arg(db::sql_name(table));
    auto q = db::exec(db, sql, {static_cast<qint64>(id)}, "read a record's uid");
    REQUIRE(q.next());
    return q.value(0).toString().toStdString();
}

}  // namespace seventhslide::test
