#pragma once

// Records that a sync takes out of the library and brings back under other
// ids: what is held open across a sync has to find them again by uid.

#include "facade_all.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/changed.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// How far above its old id a record comes back.
inline constexpr std::int64_t k_returned_by = 1000;

struct TakenRecord {
    std::string table;
    std::string uid;
    std::int64_t id = 0;
    nlohmann::json document;
};

/// Take these records (table and id) out of ``db``, an owner before what it
/// owns.
[[nodiscard]] inline std::vector<TakenRecord> take_records(
    db::Database& db, const std::vector<std::pair<std::string, std::int64_t>>& records)
{
    std::vector<TakenRecord> out;
    for (const auto& [table, id] : records) {
        INFO(table << " " << id);
        const auto uid = db::RecordUids(db).uid_of(table, id);
        REQUIRE(uid.has_value());
        auto document = db::read_record(db, table, *uid);
        REQUIRE(document.has_value());
        out.push_back({table, *uid, id, std::move(*document)});
    }
    for (const auto& r : out) {
        (void)db::delete_record(db, r.table, r.uid);
    }
    return out;
}

/// Bring ``taken`` back, each ``k_returned_by`` above the id it had.
inline void bring_back(db::Database& db, const std::vector<TakenRecord>& taken)
{
    for (const auto& r : taken) {
        INFO(r.table << " " << r.id);
        (void)db::write_record(db, r.table, r.uid, r.document, r.id + k_returned_by);
        REQUIRE(db::record_id(db, r.table, r.uid) == r.id + k_returned_by);
    }
}

/// What the app does after a sync that changed ``tables``.
inline void after_sync(app::SessionFacade& facade, std::initializer_list<const char*> tables)
{
    sync::Changed changed;
    for (const auto* table : tables) {
        changed.add_all(table);
    }
    facade.reload_after_sync(changed);
}

}  // namespace seventhslide::test
