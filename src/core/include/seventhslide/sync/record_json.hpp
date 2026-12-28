#pragma once

// A record's changes, and a deleted record's ties, as the JSON a change file
// holds of each:
//
//     {"table":"songs","key":"<uid>","created":true,"fields":{"title":"..."},
//      "words":{"topics":{"add":["Hope"],"remove":{"Joy":{"<machine>":3}},"order":["Hope"]}}}
//     {"table":"services","key":"<uid>","touched":true}
//     {"table":"web_folders","key":"<uid>","cut":["parent_id"]}
//
//     {"table":"service_items","key":"<uid>","owners":{"service_id":"<uid>"},
//      "names":[["image_files","a.png"]]}
//
// What holds nothing is left out, but for a list of words written empty
// ("order"). "cut" lists the fields a circle was cut at
// (``FieldChange::cut``), which hold null.
//
// Another computer's JSON may be made to do harm, and what is taken once is
// folded in for good: a value no row can hold would stop every later sync, on
// every computer. So all of it is checked, and what is wrong is refused with
// ``std::invalid_argument``, by a member's name where there is one. The checks
// look at the JSON and at this build's schema (``db::sync_columns``), never at
// what is in the library, so all computers of one schema refuse the same.
//
// Seam: nlohmann/json; what a table holds is db's.

#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/replicated_state.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::sync {

/// Throws unless ``change``, of record ``id``, is one that every computer
/// takes from the file ``file``, whose writer had ``seen``. What is read is
/// held to it (``record_from_json``); so is what is written, by its writer.
void check_record(const RecordId& id, const RecordChanges& change, const FileId& file, const FileCounts& seen);
/// Likewise of a deleted record.
void check_deleted(const RecordId& id, const Ties& ties);
/// Throws unless ``field`` of record ``id``, one that syncs, may hold ``value``:
/// for a table's part, its rows.
void check_value(const RecordId& id, const std::string& field, const nlohmann::json& value);

/// The record that ``entry``, an object, names by "table" and "key". Throws
/// unless it is one that syncs.
[[nodiscard]] RecordId record_id_from_json(const nlohmann::json& entry);

[[nodiscard]] nlohmann::json record_to_json(const RecordId& id, const RecordChanges& change);
[[nodiscard]] nlohmann::json deleted_to_json(const RecordId& id, const Ties& ties);
/// Appends ``record_to_json``'s text to ``out``, with no copy made of the values,
/// and what it writes of parts to ``parts``.
void append_record(std::string& out, const RecordId& id, const RecordChanges& change, PartTexts& parts);

/// Throws for what ``record_to_json`` does not write and for what
/// ``check_record`` does not take.
[[nodiscard]] std::pair<RecordId, RecordChanges> record_from_json(nlohmann::json entry, const FileId& file,
                                                                  const FileCounts& seen);
[[nodiscard]] std::pair<RecordId, Ties> deleted_from_json(const nlohmann::json& entry);
/// The records of one part of a delete, an array of those.
[[nodiscard]] std::map<RecordId, Ties> deleted_records_from_json(const nlohmann::json& entries);

/// The bytes a record, or a deleted one, takes in a file.
[[nodiscard]] std::size_t entry_size(const RecordId& id, const RecordChanges& change);
[[nodiscard]] std::size_t entry_size(const RecordId& id, const Ties& ties);

/// Counts as JSON has them, ``{"<machine>": 3}``. Throws for anything but an
/// object of machine ids, ``k_most_computers`` at most, each with a count from
/// 1 and below ``k_max_counter``, not ``k_max_sequence``: a file may claim to
/// have seen what is not written yet.
[[nodiscard]] FileCounts counts_from_json(const nlohmann::json& j);

/// Whether ``text`` in a column of its own comes back from the database as it
/// was: a byte order mark it begins with is lost there, and U+FFFE and U+FFFF
/// come back as another character. Two texts that differ only so are two in a
/// state and one in the rows, so none may be a key or unique in a table.
[[nodiscard]] bool is_kept_text(std::string_view text);
/// Whether ``word`` may be in a list of words. It is kept inside JSON text, so
/// it may begin as it likes.
[[nodiscard]] bool is_kept_word(std::string_view word);

}  // namespace seventhslide::sync
