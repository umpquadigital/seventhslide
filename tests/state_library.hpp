#pragma once

// A library with the tables that keep its replicated state
// (``sync/state_storage.hpp``), for the tests of what a sync does to one.

#include "db_test_helpers.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/projection_writer.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/state_rules.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

#include <QString>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Catch {

template <>
struct StringMaker<seventhslide::sync::RecordId> {
    static std::string convert(const seventhslide::sync::RecordId& id) { return id.table + " " + id.key; }
};

}  // namespace Catch

namespace seventhslide::test {

/// The media file at ``path`` as every computer of a test has it.
inline db::MediaDigest media_at(const std::string& path)
{
    return {path, static_cast<std::int64_t>(path.size()), crypto::sha256_hex(path), std::nullopt};
}

/// Gives a library the state's tables.
inline void make_state_tables(db::Database& db)
{
    db.exec(R"SQL(
CREATE TABLE state_computers (
    machine_id TEXT PRIMARY KEY,
    absorbed INTEGER NOT NULL,
    built_on TEXT NOT NULL
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_records (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    record_state TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
) WITHOUT ROWID
)SQL");
    // Rows of any size, a document among them: a table with rowids keeps them
    // out of the index they are found by.
    db.exec(R"SQL(
CREATE TABLE state_values (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    held TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
)
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_names (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    named_table TEXT NOT NULL,
    named_key TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key, named_table, named_key)
) WITHOUT ROWID
)SQL");
    db.exec("CREATE INDEX idx_state_names_named ON state_names(named_table, named_key)");
    db.exec(R"SQL(
CREATE TABLE state_deletes (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    parts INTEGER NOT NULL,
    seen TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence)
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_delete_parts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    part INTEGER NOT NULL,
    file_sequence INTEGER NOT NULL,
    records TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence, part)
)
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_contexts (
    machine_id TEXT NOT NULL,
    sequence INTEGER NOT NULL,
    seen TEXT NOT NULL,
    PRIMARY KEY (machine_id, sequence)
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_contents (
    fingerprint TEXT PRIMARY KEY,
    content TEXT NOT NULL
)
)SQL");
    db.exec(R"SQL(
CREATE TABLE state_stamps (
    machine_id TEXT PRIMARY KEY,
    sequence INTEGER NOT NULL,
    digest TEXT NOT NULL,
    signature TEXT NOT NULL
) WITHOUT ROWID
)SQL");
    db.exec(R"SQL(
CREATE TABLE sync_placed (
    record_table TEXT NOT NULL,
    record_key TEXT NOT NULL,
    owners TEXT NOT NULL,
    PRIMARY KEY (record_table, record_key)
) WITHOUT ROWID
)SQL");
}

/// A new library in memory, with those.
inline db::Database state_library()
{
    auto db = memory_library();
    make_state_tables(db);
    return db;
}

/// Gives a library that has no uid the one ``uid``, as joining another's does.
inline void set_library_uid(db::Database& db, const std::string& uid)
{
    db::exec(db, QStringLiteral("INSERT INTO library_meta (key, value) VALUES (?, ?)"),
             {db::sql_text(db::k_library_uid_key), db::sql_text(uid)}, "set the library's uid");
}

/// Checks that the rows are the records shown, each as the state has it. The
/// row of the library's own uid is the computer's, and no record's.
inline void check_rows(db::Database& db, sync::StateStorage& storage, sync::ReplicatedState& state,
                       const sync::StateView& view)
{
    db::RecordRows rows(db);
    std::set<sync::RecordId> here;
    std::set<sync::RecordId> shown;
    for (const auto table : db::record_tables_in_order()) {
        for (auto& key : db::record_keys(db, table)) {
            here.insert({std::string(table), std::move(key)});
        }
    }
    for (const auto& [id, record] : view.records) {
        if (record.shown) {
            shown.insert(id);
        }
    }
    const auto the_uid = [](const sync::RecordId& id) { return db::is_the_librarys_uid(id.table, id.key); };
    std::erase_if(here, the_uid);
    std::erase_if(shown, the_uid);
    CHECK(here == shown);
    storage.load_values(state, shown);
    for (const auto& id : shown) {
        const auto doc = projected(state, view, id, rows.defaults(id.table));
        const auto read = rows.read(id.table, id.key);
        REQUIRE(read);
        for (const auto& [field, value] : doc.items()) {
            INFO(id.table << " " << id.key << " " << field << ": " << read->at(field) << ", not " << value);
            CHECK(sync::same_value(id, field, read->at(field), value));
        }
    }
}

/// A library whose rows show its replicated state.
class StateLibrary {
public:
    /// What the library says of itself, and all else made here so far, goes: it
    /// is another's.
    void joins()
    {
        db.exec("DELETE FROM library_meta");
        db.exec("DELETE FROM sync_outbox");
    }

    /// Folds in ``files`` and writes the rows; the records written.
    std::set<sync::RecordId> fold(const std::vector<sync::FileChanges>& files, sync::LeftRecords left = {},
                                  std::set<sync::RecordId> also = {})
    {
        sync::ReplicatedState folded;
        for (const auto& file : files) {
            join(folded, changes_of(file));
        }
        return fold_state(folded, std::move(left), std::move(also));
    }
    /// The same, of what files or a snapshot say.
    std::set<sync::RecordId> fold_state(const sync::ReplicatedState& folded, sync::LeftRecords left = {},
                                        std::set<sync::RecordId> also = {})
    {
        db::Transaction together(db);
        storage.fold(state, folded);
        const auto before = std::exchange(view, view_of(state));
        auto written = write_projection(db, storage, state, {before, view, folded, std::move(also), std::move(left)});
        together.commit();
        return written;
    }

    /// ``fold``, each record a file creates given every field, as a computer
    /// sends it.
    std::set<sync::RecordId> take(std::vector<sync::FileChanges> files, sync::LeftRecords left = {},
                                  std::set<sync::RecordId> also = {})
    {
        db::RecordRows rows(db);
        for (auto& file : files) {
            for (auto& [id, change] : file.records) {
                if (!change.created) {
                    continue;
                }
                for (const auto& [field, value] : rows.defaults(id.table).items()) {
                    if (!db::is_word_list(id.table, field)) {
                        change.fields.try_emplace(field, sync::FieldChange{value});
                    }
                }
            }
        }
        return fold(files, std::move(left), std::move(also));
    }

    /// What a capture on ``machine`` says of ``compared``; ``hidden_by_own`` as
    /// ``RowsRead`` has it.
    [[nodiscard]] std::optional<sync::FileChanges> captured(const std::string& machine,
                                                            const std::set<sync::RecordId>& compared,
                                                            std::set<sync::RecordId> hidden_by_own = {})
    {
        storage.load_values(state, compared);
        auto read = read_rows(db, view, compared);
        read.hidden_by_own = std::move(hidden_by_own);
        auto done = capture(state, view, read, {machine, sync::count_of(state.absorbed, machine) + 1},
                            state.greatest_counter + 1,
                            [this](sync::ReplicatedState& after, const std::set<sync::RecordId>& records) {
                                storage.load_contexts(after, records);
                            });
        if (done) {
            std::ranges::transform(done->media, done->media.begin(), media_at, &db::MediaDigest::path);
        }
        return done;
    }

    [[nodiscard]] std::optional<nlohmann::json> row(const sync::RecordId& id)
    {
        return db::RecordRows(db).read(id.table, id.key);
    }
    [[nodiscard]] std::optional<std::int64_t> id_of(const sync::RecordId& id)
    {
        return db::record_id(db, id.table, id.key);
    }

    /// ``check_rows``, of this one.
    void check_shown() { check_rows(db, storage, state, view); }

    db::Database db = state_library();
    sync::StateStorage storage{db};
    sync::ReplicatedState state = storage.load();
    sync::StateView view;
};

}  // namespace seventhslide::test
