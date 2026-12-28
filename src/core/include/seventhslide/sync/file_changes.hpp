#pragma once

// What one change file says was done, and the state that adds: folding a file
// in is joining ``changes_of`` it (``sync/replicated_state.hpp``).
//
// A file holds what one computer did in one go. What it says of a record is
// what its user did, not what the record then held: the fields written, each
// word added or removed, whether it was created, and whether it was *touched*.
// A touch is work that a delete made without knowing of it does not undo:
// changing a record, using it (naming it anew), or doing either to one it
// owns. Changing a record touches it without a word of it here;
// ``RecordChanges::touched`` says the rest.
//
// Seam: nlohmann/json, crypto (a content's fingerprint), db's list of what
// refers to what.

#include "seventhslide/sync/replicated_state.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {

struct FieldChange {
    /// As the record's document holds it; for a table's part, its rows.
    nlohmann::json value;
    /// A folder's parent written as none only because its user saw it at the
    /// top, where a circle of folders was cut (``RecordView::cut_from``), and
    /// changed another folder of the circle. No work on this one: it is not
    /// touched by it.
    bool cut = false;

    friend bool operator==(const FieldChange&, const FieldChange&) = default;
};

struct WordChanges {
    std::set<std::string> added;
    /// Each word removed, with the adds of it its writer had
    /// (``WordMarks::added``).
    std::map<std::string, FileCounts> removed;
    /// The whole list, when what it holds or its order changed.
    std::optional<std::vector<std::string>> order;

    friend bool operator==(const WordChanges&, const WordChanges&) = default;
};

struct RecordChanges {
    /// Then ``fields`` holds every field of it.
    bool created = false;
    /// Used, or above a record changed or used.
    bool touched = false;
    std::map<std::string, FieldChange> fields;
    std::map<std::string, WordChanges> words;

    friend bool operator==(const RecordChanges&, const RecordChanges&) = default;
};

/// The part of a delete a file holds.
struct DeletedRecords {
    /// The first file of the delete, its own when it holds all of it.
    FileId first;
    /// As ``FileChanges::seen``, of that first file.
    FileCounts seen;
    int part = 1;
    int parts = 1;
    std::map<RecordId, Ties> records;

    friend bool operator==(const DeletedRecords&, const DeletedRecords&) = default;
};

struct FileChanges {
    FileId file;
    /// The last file of what its writer sent in one go, this one's number when
    /// it is all of it. The files of one go are folded in together.
    std::int64_t last = 0;
    std::int64_t counter = 0;
    /// How many of each other computer's files its writer had folded in.
    FileCounts seen;
    std::map<RecordId, RecordChanges> records;
    std::optional<DeletedRecords> deleted;
    /// The media files it declares.
    std::vector<db::MediaDigest> media;

    friend bool operator==(const FileChanges&, const FileChanges&) = default;
};

/// What parts of records hold (``db::SyncPart``), as JSON text, each by its record
/// and field. Large, so written once: a Bible's is 5 MB.
using PartTexts = std::map<std::pair<RecordId, std::string>, std::string>;

/// The state holding what ``changes`` says and nothing else. ``parts``: those of
/// its texts that are written already.
[[nodiscard]] ReplicatedState changes_of(const FileChanges& changes, PartTexts parts = {});

}  // namespace seventhslide::sync
