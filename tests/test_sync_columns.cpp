// What a record's fields may hold, read from the schema (db/sync_columns.hpp).
#include "db_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/sync_columns.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>

#include <QSqlDatabase>
#include <QString>

#include <algorithm>
#include <cstddef>
#include <latch>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace db = seventhslide::db;
using seventhslide::db::ColumnKind;
using seventhslide::db::sync_columns;
using seventhslide::test::memory_library;

TEST_CASE("Every field of a record is known by what it may hold", "[db][sync]")
{
    auto library = memory_library();
    const auto& known = sync_columns();
    CHECK(known.fields.size() == db::record_tables_in_order().size());
    for (const auto table : db::record_tables_in_order()) {
        INFO(table);
        auto fields = db::record_fields(library, table);
        for (const auto& part : db::parts_of(table)) {
            CHECK(fields.erase(std::string(part.table)) == 1);
        }
        std::set<std::string> names;
        for (const auto& [name, column] : known.fields.at(std::string(table))) {
            CHECK(column.name == name);
            names.insert(name);
        }
        CHECK(names == fields);
    }

    const auto is = [&](std::string_view table, std::string_view field, ColumnKind kind, bool nullable) {
        INFO(table << "." << field);
        const auto& column = known.fields.find(table)->second.find(field)->second;
        CHECK(column.kind == kind);
        CHECK(column.nullable == nullable);
    };
    is("songs", "title", ColumnKind::Text, false);
    is("songs", "verse_order", ColumnKind::Text, true);
    is("songs", "transpose", ColumnKind::Integer, false);
    is("songs", "show_copyright", ColumnKind::Integer, true);
    is("web_pages", "zoom", ColumnKind::Real, false);

    REQUIRE(known.parts.size() == 1);
    const auto& verses = known.parts.at("verses");
    std::vector<std::string> columns;
    for (const auto& column : verses.columns) {
        columns.push_back(column.name);
    }
    CHECK(columns == std::vector<std::string>{"book", "chapter", "verse_num", "text"});
    REQUIRE(verses.unique.size() == 1);
    auto unique = verses.unique.front();
    std::ranges::sort(unique);
    CHECK(unique == std::vector<std::size_t>{0, 1, 2});
}

TEST_CASE("No two records of a table are held apart by more than their keys", "[db][sync]")
{
    // Two records that every computer takes must both have a row: a table's
    // unique columns are its key's or its uid, or it is a part.
    auto library = memory_library();
    for (const auto table : db::record_tables_in_order()) {
        const auto& t = *db::sync_table(table);
        std::set<std::string> key;
        if (t.as == db::SyncAs::Key) {
            for (auto columns = t.key; !columns.empty();) {
                key.emplace(db::take_key_column(columns));
            }
        } else if (t.as == db::SyncAs::Record) {
            key = {"uid"};
        }
        std::map<std::string, std::set<std::string>> indexes;
        auto q = db::exec(library,
                          QStringLiteral("SELECT list.name, info.name FROM pragma_index_list(?) AS list "
                                         "JOIN pragma_index_info(list.name) AS info WHERE list.\"unique\""),
                          {db::sql_text(table)}, "read a table's unique columns");
        while (q.next()) {
            indexes[q.value(0).toString().toStdString()].insert(q.value(1).toString().toStdString());
        }
        for (const auto& [index, columns] : indexes) {
            INFO(table << " " << index);
            CHECK(columns == key);
        }
    }
}

TEST_CASE("The columns are read once, from any thread, and leave no connection", "[db][sync]")
{
    seventhslide::test::ensure_qt_application();
    const auto connections = QSqlDatabase::connectionNames();
    constexpr std::size_t k_threads = 8;
    std::vector<const db::SyncColumns*> got(k_threads);
    std::latch all_there(k_threads);
    {
        std::vector<std::jthread> threads;
        for (auto& mine : got) {
            threads.emplace_back([&mine, &all_there] {
                all_there.arrive_and_wait();
                mine = &sync_columns();
            });
        }
    }
    CHECK(std::ranges::all_of(got, [](const auto* columns) { return columns == &sync_columns(); }));
    CHECK_FALSE(sync_columns().fields.empty());
    CHECK(QSqlDatabase::connectionNames() == connections);
}
