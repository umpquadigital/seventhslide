#pragma once

// The rules: what a replicated state (``sync/replicated_state.hpp``) shows.
// Functions of the state alone, so two computers with the same files show the
// same library.
//
// An edit or a use wins over every delete made without knowing of it, and a
// delete made by someone who knew of it wins over it.
//
// A delete *counts* against each record of its group, once all its parts are
// here, unless some create of that record saw it: one added again starts
// again. The record is *rescued* from the delete when one of these holds, and
// is *alive* when it exists and is rescued from every delete that counts
// against it:
//   1. Work: a touch of it that no delete counting against it saw. One that
//      saw no create of it is left out: its user never had the record.
//   2. An owner rescued from the delete brings back all the delete took that
//      it owned.
//   3. A name: a record that is alive brings back what it named, from the
//      deletes that took both. An entry that is alive (a picture in
//      a folder) brings back its file, which its key names, from every delete
//      made without knowing of some of the entry's work.
//   4. An entry comes back once everything its key names that went in the same
//      delete is back.
//   5. An owner comes back with what is worked on in it: from the delete that
//      took both, and from one of the owner made before the record was in it,
//      when the record is rescued by 1 or this. Its deleter must have known
//      the record there: every write of its owner that stands must be to this
//      owner. When the record was moved into two owners at once, each then
//      deleted by someone who had seen it there, the later move's comes back.
// Only work brings an owner back. What is back by 2, 3 or 4 does not.
// In a table whose records stay deleted (``db::stays_deleted``: the Sends) a
// record is alive when it exists and no delete whose parts are all here lists
// it: no create ends such a delete, and nothing rescues from it. No file that
// comes later changes that, so what the record held is dropped
// (``drop_values_past_rescue``).
//
// A record is *shown* when it is alive, every owner it reads is shown, and,
// for an entry, so is the file its key names. One that cannot be without an
// owner (``db::SyncReference::required``) and names none is not. A record it
// names otherwise reads as none while that is not shown, and the state keeps the
// name. A media file's name (a song's background) always reads as written.
//
// Seam: nlohmann/json; what refers to what is db's (``db/sync_tables.hpp``).

#include "seventhslide/sync/replicated_state.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::sync {

/// What the rules say of one record.
struct RecordView {
    bool alive = false;
    bool shown = false;
    /// The key of the owner each owner field reads; nullopt for none (a folder
    /// at the top).
    std::map<std::string, std::optional<std::string>> owners;
    /// For a folder read as at the top only because its parents go round in a
    /// circle: the parent it has. Two computers can each move a folder into
    /// the other's. The circle's folder with the smallest uid is shown at the
    /// top, with the rest under it, and is under its parent again if the
    /// circle opens.
    std::optional<std::string> cut_from;

    friend bool operator==(const RecordView&, const RecordView&) = default;
};

/// What the rules say of a state.
struct StateView {
    /// Every record of the state, those that do not exist too: what each would
    /// be under decides what a delete takes.
    std::map<RecordId, RecordView> records;
    /// The records rescued from each delete that some record is.
    std::map<FileId, std::set<RecordId>> rescued;

    [[nodiscard]] bool shows(const RecordId& id) const;

    friend bool operator==(const StateView&, const StateView&) = default;
};

/// Reads no values: a state may be judged with none of them read. Throws
/// ``std::out_of_range`` for a state without a context the rules ask for.
[[nodiscard]] StateView view_of(const ReplicatedState& state);

/// A record that another's key names.
struct NamedInKey {
    RecordId id;
    /// What it is an entry of (a folder), rather than what it is there (the
    /// folder's file).
    bool owner = false;
};

/// The records an entry's key names; none for a record of another kind.
[[nodiscard]] std::vector<NamedInKey> named_in_key(const RecordId& entry);

/// The writes of ``record``'s owner field that stand: each that no other's
/// writer had seen, the latest first. One, unless it was moved on two
/// computers at once. It reads the first whose owner is alive (the top is),
/// or the first of all when none is.
[[nodiscard]] std::vector<const FieldWrite*> kept_owner_writes(const ReplicatedState& state,
                                                               const RecordState& record,
                                                               const std::string& field);

/// The words present: in the order last written when those were the same words,
/// or by their bytes.
[[nodiscard]] std::vector<std::string> read_words(const WordList& list);

/// Whether a record named may be read.
using NamePredicate = std::function<bool(const RecordId&)>;

/// ``value``, field ``field`` of record ``id``, without the references in it
/// (``db::k_sync_references``) that ``keep`` says no to: a key of an object
/// and the entry of a list that has it left out, and the list too once it is
/// empty; a setting null. A column that does not parse holds none.
[[nodiscard]] nlohmann::json without_names(const RecordId& id, std::string_view field,
                                           const nlohmann::json& value, const NamePredicate& keep);

/// ``value``, field ``field`` of record ``id``, with the references that
/// ``from``, another value of the field, holds and ``put`` says yes to, each
/// where it is there: a key of an object with what it holds, the whole entry of
/// a list after the nearest one before it that ``value`` has too, or first.
/// Equal entries are matched in order. A setting is not put back. ``value`` when
/// either does not parse.
[[nodiscard]] nlohmann::json with_names(const RecordId& id, std::string_view field, const nlohmann::json& value,
                                        const nlohmann::json& from, const NamePredicate& put);

/// A record named inside a JSON column, and by which reference
/// (``db::SyncReference::field``).
using NameInPlace = std::pair<std::string_view, RecordId>;

/// The records ``value``, field ``field`` of record ``id``, names in its JSON;
/// none for a value that does not parse. A media file's name is not one
/// (``db::names_in``).
[[nodiscard]] std::set<NameInPlace> names_in_json(const RecordId& id, std::string_view field,
                                                  const nlohmann::json& value);

/// Whether each reference in the JSON of ``value``, field ``field`` of record
/// ``id``, is the key of a record, here or not (``is_key``); a setting may
/// also be null, naming none. Any other value there has no row to be written
/// to. True for a value that does not parse, of which none is read.
[[nodiscard]] bool names_are_keys(const RecordId& id, std::string_view field, const nlohmann::json& value,
                                  const NamePredicate& is_key);

/// What ``field`` of record ``id`` holds, as the record's document would: its
/// last write, less the names of what ``view`` does not show; for a list of
/// words, the list as JSON text; for an owner, the owner read. For a table's
/// part it is the fingerprint of its content. nullopt when nothing wrote it:
/// it then holds the schema's default. Throws ``std::logic_error`` when the
/// record's values were not read.
[[nodiscard]] std::optional<nlohmann::json> read_field(const ReplicatedState& state, const StateView& view,
                                                       const RecordId& id, const std::string& field);

/// Drop what the deleted records hold that nothing can bring back
/// (``db::stays_deleted``: a Send holds the whole program it sent).
/// To be called after every ``join``: the state then is still the same for the
/// same files.
void drop_values_past_rescue(ReplicatedState& state);

}  // namespace seventhslide::sync
