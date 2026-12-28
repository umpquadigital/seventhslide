#pragma once

// Every table that syncs read as records, and written back: the document a
// record travels between computers as.
//
// A record is named by its key, as the outbox names it (``sync_outbox.hpp``):
// a uid, a setting's key, a file's name, a folder item's folder uid and
// filename joined by "/", an output's id. Its document is a JSON object of
// what the record holds, and nothing that only means something in this file:
//   - every column but the local ``id``, the ``uid`` and the key columns,
//     which the key already says;
//   - a reference (``k_sync_references``) as the uid of the record it points
//     at, or null; a reference inside JSON likewise, inside the JSON text;
//   - the rows that belong to it (``SyncAs::Part``) under their table's
//     name, as ``{"columns": [...], "rows": [[...], ...]}`` in the order they
//     were added (a Bible's verses: the order of its books is that order),
//     each row without its ``id`` or the reference to its owner.
// Values are as SQLite holds them: integers, reals, text and null. A JSON
// column stays the text it is, unless it holds a reference: then it is the
// same JSON with the reference turned, written out afresh.
//
// The documents are driven by the schema itself (each table's columns) and
// by ``sync_tables.hpp``, so a column added later syncs without a change
// here, and a reference added there is translated.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/record_uids.hpp"
#include "seventhslide/db/sync_tables.hpp"

#include <QSqlQuery>
#include <QString>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::db {

/// The largest record that syncs, as its document's JSON: a long Bible, with
/// room to spare. A larger one is never sent; a Bible that large is not
/// imported, nor a song or a Freeform item saved (``write_sendable``).
inline constexpr std::size_t k_largest_record = 12 * 1024 * 1024;
/// What a file between computers holds beside a record's document, at most:
/// its table, key and versions, its media, a change file's label and signed
/// line. A file of the largest record has this much room for the rest.
inline constexpr std::size_t k_record_allowance = 1024 * 1024;

/// The tables whose records sync on their own, each after every table its
/// records refer to (a service item after services, songs and Bibles), so
/// records written in this order find what they point at.
[[nodiscard]] std::vector<std::string_view> record_tables_in_order();

/// The key of every record of ``table`` here: a library put online has
/// everything to send. Throws ``std::invalid_argument`` for a table that does
/// not sync on its own (a part, or this computer's bookkeeping).
[[nodiscard]] std::vector<std::string> record_keys(Database& db, std::string_view table);

/// Whether ``table`` holds any record (one ``record_keys`` would list),
/// without listing them.
[[nodiscard]] bool has_records(Database& db, std::string_view table);
/// Whether the library holds any record but its own facts (``library_meta``),
/// which a new, empty one has too.
[[nodiscard]] bool has_records(Database& db);

/// ``table``'s record ``key`` as its document, or nullopt when there is none.
/// A reference to a record that is not here reads as null (an object keyed by
/// ids leaves the entry out).
[[nodiscard]] std::optional<nlohmann::json> read_record(Database& db, std::string_view table,
                                                         std::string_view key);

/// "too large to sync (14 MB; the most is 12 MB)", for a record of ``bytes``.
[[nodiscard]] std::string too_large_to_sync(std::size_t bytes);

/// Run ``write``, the statement that adds a record of ``table`` (one of those
/// with a uid) or, given ``id``, changes that one. A record it leaves larger
/// than ``k_largest_record`` is written only when it was at least as large
/// before; otherwise nothing is, and a ``std::runtime_error`` says so for
/// people, by the record's name. ``write`` may be run a second time.
void write_sendable(Database& db, std::string_view table, std::optional<std::int64_t> id,
                    const std::function<QSqlQuery()>& write);

/// ``value``, field ``field`` of ``table``'s record ``key``. Of the column that
/// holds the record's own id (``SyncAs::JsonId``), one that holds none, or
/// another's, is given that id: no row can hold it otherwise.
[[nodiscard]] nlohmann::json with_own_id(std::string_view table, std::string_view key, std::string_view field,
                                         nlohmann::json value);

struct RecordWrite {
    /// False when a reference the record cannot be without (its service, its
    /// folder) names a record that is not here; nothing was written.
    bool written = false;
    /// References to records that are not here, written as null (or left
    /// out, for an object keyed by ids): to try again once those arrive.
    std::vector<std::string> unresolved;
    /// The records those name that are not here, by table and key (empty for
    /// a reference that is no key); not written, only one it cannot be
    /// without.
    std::set<std::pair<std::string, std::string>> missing;
};

/// Write ``document`` as ``table``'s record ``key``, adding it or replacing
/// what it holds, all at once. A field the document leaves out keeps what the
/// record had (its default, for a new one); a Bible without ``verses`` keeps
/// its verses. A record added takes ``id_here`` when given and free: a record
/// that comes back after a delete takes the id it had, so what still points
/// at it by that id (inside JSON, where no foreign key reaches) finds it.
/// Throws ``std::invalid_argument`` for a field the table does not have, and
/// ``std::runtime_error`` when the database refuses the write.
RecordWrite write_record(Database& db, std::string_view table, std::string_view key,
                         const nlohmann::json& document,
                         std::optional<std::int64_t> id_here = std::nullopt);

/// The fields a document of ``table``'s records holds (above): what
/// ``write_record`` takes. Throws ``std::invalid_argument`` for a table that
/// does not sync on its own.
[[nodiscard]] std::set<std::string> record_fields(Database& db, std::string_view table);

/// The id here of ``table``'s record ``key``, for a table that syncs by uid;
/// nullopt for one that is not here, or a table of another kind.
[[nodiscard]] std::optional<std::int64_t> record_id(Database& db, std::string_view table,
                                                    std::string_view key);

/// Whether ``table``'s record ``key`` is here, without reading it.
[[nodiscard]] bool record_exists(Database& db, std::string_view table, std::string_view key);

/// Delete ``table``'s record ``key``, with what belongs to it. Returns false
/// when there was none.
bool delete_record(Database& db, std::string_view table, std::string_view key);

/// The records of a library, read and written with each statement prepared
/// once, however many they are. Nothing else adds or deletes an output while it
/// lives. Its statements belong to ``db``: one is kept no longer than the
/// library stays open. The functions above are for one record.
class RecordRows {
public:
    explicit RecordRows(Database& db) : uids_(db) {}

    /// Whether ``table``'s record ``key`` is here.
    [[nodiscard]] bool holds(std::string_view table, std::string_view key);

    /// ``read_record``, less the rows that belong to the record
    /// (``read_part``): a Bible is read without its verses.
    [[nodiscard]] std::optional<nlohmann::json> read(std::string_view table, std::string_view key);

    /// What a record's document holds under ``part``: its rows of that table.
    [[nodiscard]] nlohmann::json read_part(const SyncPart& part, std::string_view owner);

    /// What ``read`` would give of a new record of ``table`` nothing was said
    /// of: each field with the schema's default, or for a column that has none
    /// and may not be null its type's empty value ("" or 0). A default that is
    /// no literal, as the time now, is none: each computer would have its own.
    /// An owner it cannot be without (``SyncReference::required``) is null.
    [[nodiscard]] const nlohmann::json& defaults(std::string_view table);

    /// ``write_record``.
    RecordWrite write(std::string_view table, std::string_view key, const nlohmann::json& document,
                      std::optional<std::int64_t> id_here = std::nullopt);

    /// ``delete_record``.
    bool remove(std::string_view table, std::string_view key);

private:
    /// The rows that hold each id, for a table whose id is in its JSON: a
    /// record is the first of them.
    using JsonIds = std::map<std::string, std::set<std::int64_t>, std::less<>>;

    QSqlQuery& statement(const QString& sql, std::string_view context);
    /// Those of ``t``, read once.
    JsonIds& json_ids(const SyncTable& t);
    std::optional<std::int64_t> find(std::string_view table, std::string_view key);
    void write_part(const SyncPart& part, std::int64_t owner, const nlohmann::json& value);

    RecordUids uids_;
    std::map<QString, QSqlQuery> statements_;
    std::map<std::string, nlohmann::json, std::less<>> defaults_;
    std::map<std::string, JsonIds, std::less<>> json_ids_;
};

/// The keys of the records ``table``'s record ``key``, holding ``document``
/// (as ``read_record`` reads it, or its shared form), names: every uid in it
/// (32 lower-case hex digits, wherever they are, JSON held as text and an
/// object's member names too, but for the owner in a Freeform's own file's
/// URL, which says only where the file is kept), the media files it names
/// where a record may name one (``k_sync_file_names``: a string that is the
/// file's name or a path or URL ending in it), and the parts of a key that joins two (a
/// folder's entry: the folder's uid and the file's name). Naming a record
/// counts as using it.
[[nodiscard]] std::set<std::string> names_in(std::string_view table, std::string_view key,
                                             const nlohmann::json& document);

/// The media files ``table``'s record ``key``, holding ``document``, owns
/// (``k_sync_files``): paths under the media folder ("images/<name>"), in
/// order, each once. A file named in a URL ("/static/theme_backgrounds/
/// <name>") is found wherever the document holds it.
[[nodiscard]] std::vector<std::string> files_owned(std::string_view table, std::string_view key,
                                                   const nlohmann::json& document);

}  // namespace seventhslide::db
