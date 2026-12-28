#pragma once

// What a synced library holds, as every computer that has it knows it: the
// *replicated state*. It is made of the change files folded in, and of nothing
// else: not of the order they came in, nor of the computer they came to. So
// two computers with the same files hold the same state, and the rules
// (``sync/state_rules.hpp``) show both the same library.
//
// That rests on the join. Every part of a state only grows, and joins by what
// holds however the parts meet: the greater of two counts, the later of two
// writes, both of two sets. Joining states is commutative, associative and
// idempotent, and folding in a file is joining what it adds
// (``sync/file_changes.hpp``).
//
// A state of another computer's making (a snapshot) may contradict the one
// here: say otherwise of the same file. Then the order they join in may tell,
// but what they join to still holds together: a file's context, a delete and
// what one file wrote in a place stay as they are here, a record says a delete
// names it when one of the delete's parts here does, and none is kept that only
// a part not taken names.
//
// Nothing is ever taken out. A deleted record keeps all it held, with the
// deletes that name it: whether it is still there is for the rules to say, and
// a change that arrives years later may say so.
//
// A state is in two parts, by what they cost. ``records`` is what the rules
// read of every record, small and read whole. ``values`` is what the records
// hold. A record in ``records`` with nothing in ``values`` is one whose values
// were not read from where the state is kept; to join a value into it, or to
// read a field of it, is an error (``std::logic_error``), never an empty record.
//
// Seam: nlohmann/json; a record's name, a version and a media file's digest
// are db's.

#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/db/sync_outbox.hpp"

#include <nlohmann/json.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// A record, by its table and its key (``db::is_sync_key``).
using RecordId = db::MarkedRecord;

/// A change file: the ``sequence``-th of computer ``machine``'s.
struct FileId {
    std::string machine;
    std::int64_t sequence = 0;

    friend auto operator<=>(const FileId&, const FileId&) = default;
};

/// How many of each computer's change files something was made with, or holds:
/// always its first ones, as a computer's files are folded in in their order.
using FileCounts = std::map<std::string, std::int64_t>;

/// No file's number reaches this, so the files of all computers can be counted.
inline constexpr std::int64_t k_max_sequence = std::int64_t{1} << 40;
/// The most computers that counts in a file name.
inline constexpr std::size_t k_most_computers = 1024;

/// How many of ``machine``'s files ``counts`` counts.
[[nodiscard]] std::int64_t count_of(const FileCounts& counts, const std::string& machine);

/// Counts at least as many files of each computer in ``counts`` as ``more`` does.
void raise(FileCounts& counts, const FileCounts& more);

/// Whether ``file`` is among the files ``counts`` counts: whether what was
/// made with them *saw* it.
[[nodiscard]] bool saw(const FileCounts& counts, const FileId& file);

/// How many files ``counts`` counts, of all computers.
[[nodiscard]] std::int64_t files_counted(const FileCounts& counts);

/// The greatest counter a state of ``files`` files may have. A file that would
/// take it past this waits until more are here: one that says it is far ahead
/// is not to use up the counters of all. Counters go up by one from file to
/// file, so no honest one comes near.
[[nodiscard]] constexpr std::int64_t most_counter(std::int64_t files)
{
    return 1024 * files;
}

/// The file that wrote a value, in the order writes compete in: by its
/// counter, then its computer (``db::SyncVersion``).
struct WrittenBy {
    std::int64_t counter = 0;
    FileId file;

    friend auto operator<=>(const WrittenBy&, const WrittenBy&) = default;
};

/// A field's value as one file wrote it. The value is as the record's document
/// holds it (``db/sync_records.hpp``): JSON as its text, a reference as the
/// key of the record it names. For a table's part (a Bible's verses) it is the
/// fingerprint of its content (``ReplicatedState::contents``).
struct FieldWrite {
    nlohmann::json value;
    WrittenBy by;

    friend bool operator==(const FieldWrite&, const FieldWrite&) = default;
};

/// What was done with one word of a list of words.
struct WordMarks {
    /// By computer, its last file that added the word.
    FileCounts added;
    /// By computer, its last add of the word that some remove had seen.
    FileCounts removed;

    /// Whether some computer's add of it no remove had seen: a remove takes
    /// away only what its writer had.
    [[nodiscard]] bool present() const;

    friend bool operator==(const WordMarks&, const WordMarks&) = default;
};

/// A list of words as one file wrote it, for the order they are in.
struct WordOrder {
    std::vector<std::string> words;
    WrittenBy by;

    friend bool operator==(const WordOrder&, const WordOrder&) = default;
};

/// A field that holds a list of words (``db::is_word_list``).
struct WordList {
    std::map<std::string, WordMarks> words;
    /// As last written.
    std::optional<WordOrder> order;

    friend bool operator==(const WordList&, const WordList&) = default;
};

/// What the rules read of a record. It *exists* once a create of it is here:
/// until then a change to it, a use or a delete is kept, and shows nothing.
struct RecordState {
    /// The files that created it: each computer's first and last. A computer's
    /// later files have seen all its earlier ones had, so a delete saw some
    /// create of a computer's when it saw the first, and some create of a
    /// computer's saw a delete when the last did.
    FileCounts first_creates;
    FileCounts last_creates;
    /// The files that touched it, changed or used: each computer's last, for
    /// the same reason.
    FileCounts touches;
    /// The fields that name an owner (``db::SyncReference::owner``): each
    /// computer's last write, by field, then computer. Which of them another
    /// had seen is worked out when they are read (``kept_owner_writes``): a
    /// write dropped here for one that saw it would come back, or not, by the
    /// order the files came in.
    std::map<std::string, std::map<std::string, FieldWrite>> owners;
    /// The deletes that name it (``ReplicatedState::deletes``), each with the
    /// number of its part that does: the lowest, where several do. Follows
    /// from the parts here, and is kept for the rules to look up.
    std::map<FileId, int> deleted_by;

    [[nodiscard]] bool exists() const { return !last_creates.empty(); }

    friend bool operator==(const RecordState&, const RecordState&) = default;
};

/// What a record holds, but for its key and its owners.
struct RecordValues {
    /// Each field's last write.
    std::map<std::string, FieldWrite> fields;
    std::map<std::string, WordList> words;

    [[nodiscard]] bool empty() const { return fields.empty() && words.empty(); }

    friend bool operator==(const RecordValues&, const RecordValues&) = default;
};

/// What a deleted record was tied to, as the computer that deleted it had it.
struct Ties {
    /// Its owners, by the field that names each.
    std::map<std::string, RecordId> owners;
    /// The records it named otherwise.
    std::set<RecordId> names;

    friend bool operator==(const Ties&, const Ties&) = default;
};

/// The records of a delete that one file holds.
struct DeletePart {
    FileId file;
    std::map<RecordId, Ties> records;

    friend bool operator==(const DeletePart&, const DeletePart&) = default;
};

/// All that one computer deleted in one go, its *group*, in one file or in as
/// many as it takes. Named by its first file.
struct Delete {
    /// What its computer had when its user deleted, that first file included.
    FileCounts seen;
    /// How many files it is in.
    int parts = 1;
    /// Those here, by number, from 1.
    std::map<int, DeletePart> parts_here;

    /// Until all of it is here it deletes nothing.
    [[nodiscard]] bool complete() const;

    friend bool operator==(const Delete&, const Delete&) = default;
};

struct ReplicatedState {
    /// How many of each computer's files are folded in.
    FileCounts absorbed;
    /// The greatest counter among them: a new file's is one more.
    std::int64_t greatest_counter = 0;
    /// What the writer of each file had when it wrote it, the file included:
    /// only for a file with a create, an owner or a delete in it, or a value
    /// that may be kept beside another's (``db::keeps_both``). Of no other do
    /// the rules or the copies (``sync/copies.hpp``) ask what it saw.
    std::map<FileId, FileCounts> contexts;
    /// For each writer, the most of each other computer's files that a file of
    /// its here was made with: what a snapshot vouches for.
    std::map<std::string, FileCounts> built_on;
    std::map<RecordId, RecordState> records;
    std::map<RecordId, RecordValues> values;
    /// By each one's first file.
    std::map<FileId, Delete> deletes;
    /// The media files declared, by path: each as first declared.
    std::map<std::string, db::MediaDigest> media;
    /// The content of the parts (a Bible's verses) as JSON text, by its
    /// SHA-256: held once, however many Bibles have it.
    std::map<std::string, std::string> contents;

    friend bool operator==(const ReplicatedState&, const ReplicatedState&) = default;
};

/// ``into`` with all ``other`` holds too. Each must hold together by itself, as
/// one made of files does: the records its deletes name are in it, with their
/// values, and nothing of a file it does not count. Throws
/// ``std::logic_error``, and leaves ``into`` as it was, when ``other`` holds a
/// value of a record whose values in ``into`` were not read.
void join(ReplicatedState& into, const ReplicatedState& other);
/// The same, its contents, which are large, taken and not copied.
void join(ReplicatedState& into, ReplicatedState&& other);

}  // namespace seventhslide::sync
