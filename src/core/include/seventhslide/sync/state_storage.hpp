#pragma once

// How a library keeps its replicated state (``sync/replicated_state.hpp``) in
// its database, so that a sync reads and writes what it needs. The tables are
// the caller's to make.
//
// The rules read the ``RecordState`` of every record, and no record's values. So:
//
//   state_computers     a row for each computer: how many of its files are
//                       folded in, and the most of the others' they were made
//                       with.
//   state_records       a row for each record: its ``RecordState``.
//   state_values        a row for each record: its fields and words.
//   state_names         a row for each record that a record's values name
//                       (``db::k_sync_references``, but for owners): what
//                       to look at when a record is shown or hidden.
//   state_delete_parts  a row for each part of a delete.
//   state_contexts      a row for each file whose writer's files are kept.
//   state_contents      a row for each content of a part (a Bible's verses).
//   sync_state          the greatest counter, under ``state_counter``.
//
// The media files declared are ``SyncBookkeeping``'s (``sync_media``), and are
// not kept here.
//
// Seam: nlohmann/json in rows, db's queries.

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/replicated_state.hpp"

#include <set>
#include <string>
#include <string_view>

namespace seventhslide::sync {

class StateStorage {
public:
    explicit StateStorage(db::Database& db)
        : db_(db)
    {
    }

    /// The state as the rules read it (``view_of``): no record's values, and
    /// of the contexts only those the rules ask for.
    [[nodiscard]] ReplicatedState load();

    /// Reads into ``state`` the values of those of ``records`` it holds
    /// without them.
    void load_values(ReplicatedState& state, const std::set<RecordId>& records);

    /// Reads into ``state`` the contexts the rules ask for of ``records`` that
    /// it does not hold: of those a change joined to it elsewhere than here
    /// (``fold``) is of.
    void load_contexts(ReplicatedState& state, const std::set<RecordId>& records);

    /// The content kept under ``fingerprint``. Throws ``std::out_of_range``
    /// when there is none.
    [[nodiscard]] std::string content(std::string_view fingerprint);

    /// The records whose values name one of ``records``.
    [[nodiscard]] std::set<RecordId> named_by(const std::set<RecordId>& records);

    /// Folds ``changes`` into ``state``, and keeps it, all at once: the values
    /// they change are read first, and those nothing can bring back are
    /// dropped (``drop_values_past_rescue``). The contents they bring are kept,
    /// and not left in ``state``. The media files they declare are joined into
    /// ``state`` and are the caller's to keep, in the same transaction.
    ///
    /// ``state`` is the one ``load`` gave, with all that was folded in since.
    /// When this throws, or a transaction it is in is rolled back, ``state`` is
    /// ahead of what is kept: ``load`` it again. What one computer sent in
    /// several files is folded in one transaction, all of them or none.
    void fold(ReplicatedState& state, const ReplicatedState& changes);

private:
    void read_contexts(ReplicatedState& state, const std::set<FileId>& files);
    void save_records(const ReplicatedState& state, const std::set<RecordId>& records);
    void save_values(const ReplicatedState& state, const std::set<RecordId>& records);

    db::Database& db_;
};

}  // namespace seventhslide::sync
