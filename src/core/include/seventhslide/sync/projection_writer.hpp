#pragma once

// The projection (``sync/projection.hpp``) written to the library's rows:
// only the rows that differ from it, in an order the foreign keys never act
// in. What is added goes in first, each after its owners; then what changed,
// a record that moved among it; then what is no longer shown goes. So a row
// that left a folder is out of it when the folder's row goes, and its CASCADE
// takes nothing that is shown.
//
// A record added gets a new id here, also one that was here before. So every
// record that names one added is written too, by the id it has now.
//
// Work in the rows that the state does not hold is *left*: a record the size
// limit keeps here, or an edit made after a commit that failed. The rows of
// the owners it is under stay with it.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/state_storage.hpp"

#include <map>
#include <set>
#include <string>

namespace seventhslide::sync {

/// The records left: every one with work in its row that the state has not,
/// whatever the change is, with the fields that work is in. Its others are
/// written, when it is shown or its row stays for one under it. One with no row
/// stays gone, with what is in it, and what the state moves into it stays where
/// it is.
using LeftRecords = std::map<RecordId, std::set<std::string>>;

/// What the rows are written for.
struct ProjectionChange {
    /// What the rows show, but for what is left in them.
    const StateView& before;
    const StateView& after;
    /// What came to the state between the two.
    const ReplicatedState& folded;
    /// Records to write though nothing of theirs changed: one whose row was
    /// kept for a record left under it that is left no more; every record,
    /// to write over work that is discarded.
    std::set<RecordId> also;
    LeftRecords left;
};

/// Writes the rows ``state`` shows, in one transaction or as part of the one
/// running, and says which records' rows that added, changed or took away. The
/// values it needs are read into ``state``.
///
/// A row that is not shown stays while one that is left, or stays where it is,
/// is under it, and reads as the state has it, less an owner that has no row.
/// The marks (``db/sync_outbox.hpp``) of the records looked at are cleared, but
/// for those of such records. Throws ``std::logic_error`` for a reference to a
/// record that has no row where the state shows one.
std::set<RecordId> write_projection(db::Database& db, StateStorage& storage, ReplicatedState& state,
                                    const ProjectionChange& change);

}  // namespace seventhslide::sync
