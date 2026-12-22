#pragma once

// A record's local id and its uid, each found from the other. A uid names a
// record on every computer of its library; a local id is this database's own.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"

#include <QSqlQuery>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::db {

/// Local ids turned to uids and back, in tables whose records have a uid
/// (``SyncAs::Record``, db/sync_tables.hpp). Each statement is prepared once
/// for each table, however many records are looked up. Its statements belong
/// to ``db``: one is kept no longer than the library stays open.
class RecordUids {
public:
    explicit RecordUids(Database& db) : db_(db) {}

    [[nodiscard]] Database& db() noexcept { return db_; }

    /// The uid of ``table``'s record ``id``; nullopt when there is none.
    [[nodiscard]] std::optional<std::string> uid_of(std::string_view table, std::int64_t id);

    /// The local id of ``table``'s record ``uid``; nullopt when there is none.
    [[nodiscard]] std::optional<std::int64_t> id_of(std::string_view table, std::string_view uid);

private:
    using Statements = std::map<std::string, QSqlQuery, std::less<>>;

    QSqlQuery& statement(Statements& kept, std::string_view table, const char* sql,
                         std::string_view context);

    Database& db_;
    Statements uid_of_;
    Statements id_of_;
};

}  // namespace seventhslide::db
