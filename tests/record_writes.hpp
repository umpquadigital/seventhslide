#pragma once

// One record written or deleted as a sync does it (``db::RecordRows``): what
// another computer changed, or a library to begin with.

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_records.hpp>

#include <nlohmann/json.hpp>

#include <string_view>

namespace seventhslide::test {

inline db::RecordWrite write_record(db::Database& db, std::string_view table, std::string_view key,
                                    const nlohmann::json& document)
{
    return db::RecordRows(db).write(table, key, document);
}

inline bool delete_record(db::Database& db, std::string_view table, std::string_view key)
{
    return db::RecordRows(db).remove(table, key);
}

}  // namespace seventhslide::test
