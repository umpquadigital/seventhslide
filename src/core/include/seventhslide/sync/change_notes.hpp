#pragma once

// What a change file this computer sent changed, as the shared log notes it
// (``shared_log.hpp``): the records people know, not the tables they are kept
// in. A service's items are the service ("items" changed), and a signage
// program's outputs and entries the program ("outputs", "schedule"); a song's verse order
// or theme kept in a style profile is the song's ("verse_order", "theme_map");
// a folder's files, the library's own facts and its settings are not noted,
// nor a record only moved among its neighbours.
//
// Whoever sends keeps a ``NotedRecord`` of each change as it sends it (the
// record as it was before is at hand then, and only then); ``change_notes``
// turns them into the log's items, reading titles it lacks from the library.
//
// Seam: nlohmann/json, Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/shared_log.hpp"

#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// What was done with one record, as much of it as the notes need.
struct NotedRecord {
    std::string table;
    std::string key;
    bool added = false;
    bool removed = false;
    /// For a change: the fields it changed.
    std::vector<std::string> fields;
    /// What the record is called, from its document.
    std::string title;
    /// What a part of another record is part of, by uid: a service item's
    /// service, a program output's or entry's program.
    std::string owner;
    /// A style profile's songs whose verse order, or theme, it changed.
    std::set<std::string> verse_orders;
    std::set<std::string> themes;

    friend bool operator==(const NotedRecord&, const NotedRecord&) = default;
};

/// What was done with ``table``'s record ``key``: ``before`` is its document as
/// the others had it, null for one added, ``after`` as they have it now, null
/// for one removed, and ``fields`` what was written of one changed. Of one
/// changed ``before`` is only told from null, unless ``goes_by_before``.
[[nodiscard]] NotedRecord noted_record(std::string_view table, std::string_view key, const nlohmann::json& before,
                                       const nlohmann::json& after, std::vector<std::string> fields);

/// Whether the note of one changed in ``table`` goes by what its document was: it
/// does for a style profile, which says by it which songs are changed.
[[nodiscard]] bool goes_by_before(std::string_view table);

struct ChangeNotes {
    std::vector<LogItem> items;
    LogCounts counts;
};

/// The records ``sent`` changed, as the log notes them, each once; none when
/// nothing people know changed.
[[nodiscard]] ChangeNotes change_notes(db::Database& db, const std::vector<NotedRecord>& sent);

}  // namespace seventhslide::sync
