#include "seventhslide/db/state_tables.hpp"

#include <array>
#include <string>

namespace seventhslide::db {
namespace {

struct Table {
    const char* name;
    const char* sql;
};

constexpr std::array k_state_tables{
    Table{"state_computers", R"SQL(
CREATE TABLE IF NOT EXISTS state_computers (
    machine_id TEXT PRIMARY KEY,
    absorbed INTEGER NOT NULL,
    built_on TEXT NOT NULL
) WITHOUT ROWID
)SQL"},
    Table{"state_records", R"SQL(
CREATE TABLE IF NOT EXISTS state_records (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    record_state TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
) WITHOUT ROWID
)SQL"},
    // Rows of any size, a document among them: a table with rowids keeps them
    // out of the index they are found by.
    Table{"state_values", R"SQL(
CREATE TABLE IF NOT EXISTS state_values (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    held TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
)
)SQL"},
    Table{"state_names", R"SQL(
CREATE TABLE IF NOT EXISTS state_names (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    named_table TEXT NOT NULL,
    named_key TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key, named_table, named_key)
) WITHOUT ROWID
)SQL"},
    Table{"state_deletes", R"SQL(
CREATE TABLE IF NOT EXISTS state_deletes (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    parts INTEGER NOT NULL,
    seen TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence)
) WITHOUT ROWID
)SQL"},
    Table{"state_delete_parts", R"SQL(
CREATE TABLE IF NOT EXISTS state_delete_parts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    part INTEGER NOT NULL,
    file_sequence INTEGER NOT NULL,
    records TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence, part)
)
)SQL"},
    Table{"state_contexts", R"SQL(
CREATE TABLE IF NOT EXISTS state_contexts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    seen TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence)
) WITHOUT ROWID
)SQL"},
    Table{"state_contents", R"SQL(
CREATE TABLE IF NOT EXISTS state_contents (
    fingerprint TEXT PRIMARY KEY,
    content TEXT NOT NULL
)
)SQL"},
    Table{"state_stamps", R"SQL(
CREATE TABLE IF NOT EXISTS state_stamps (
    machine_id TEXT PRIMARY KEY,
    sequence INTEGER NOT NULL,
    digest TEXT NOT NULL,
    signature TEXT NOT NULL
) WITHOUT ROWID
)SQL"},
    Table{"sync_placed", R"SQL(
CREATE TABLE IF NOT EXISTS sync_placed (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    owners TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
) WITHOUT ROWID
)SQL"},
};

}  // namespace

void create_state_tables(Database& db)
{
    Transaction together(db);
    for (const auto& table : k_state_tables) {
        db.exec(table.sql);
    }
    db.exec("CREATE INDEX IF NOT EXISTS idx_state_names_named ON state_names(named_table, named_key)");
    together.commit();
}

bool has_state_tables(Database& db)
{
    return db.query_int("SELECT EXISTS (SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'state_computers')")
           != 0;
}

void drop_state_tables(Database& db)
{
    Transaction together(db);
    for (const auto& table : k_state_tables) {
        db.exec(std::string("DROP TABLE IF EXISTS ") + table.name);
    }
    together.commit();
}

}  // namespace seventhslide::db
