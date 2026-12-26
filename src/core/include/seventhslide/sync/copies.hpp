#pragma once

// The copies this computer makes of its user's work that others' beat.
//
// A song or a document (``db::k_sync_keep_both``) changed differently on two
// computers at once keeps both: the later change is what it holds, and the
// computer whose change lost adds a record beside it, as it showed it, named
// "<name> (from <computer>)". Only that computer does, when it folds in what
// beat it, in a file or a snapshot: one copy of a record for all of its writes
// that lose at once. The uid comes from the last of those, so what is folded in
// again, after a commit that failed, makes the same record. What beat it may be
// its own, sent under an id it had before, when neither knew of the other.
//
// No copy is made of a change its writer had seen the other's before, of one
// to a field the later change always wins (``db::latest_wins``), of words,
// which join, or of a record this computer did not show or has deleted since;
// nor when what is read in its place was here before, as when an owner comes
// back.
//
// Seam: nlohmann/json, crypto (a copy's uid).

#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// The computer a library is synced on.
struct ThisComputer {
    /// The ids it writes files under: the one it has now last, those it had
    /// before by age.
    std::vector<std::string> machines;
    /// What its people call it.
    std::string name;
    /// Whether what its user does is sent. A viewer's is not, nor a holder's.
    bool edits = true;
    /// Whether the library is another's that it joined, not one it put online.
    bool joined = false;
};

/// A state and what it shows.
struct ShownState {
    const ReplicatedState& state;
    const StateView& view;
};

/// The copies that ``folded``, joined to ``before`` to make ``after``, asks for,
/// as what a change file says of each. ``before`` holds at least the counts of
/// what was folded in and the records that ``folded`` writes fields or owners
/// of, with their values and the contexts the rules ask for
/// (``StateStorage::load_contexts``); ``after`` holds those records so too, and
/// the contexts ``folded`` has. ``defaults`` are by table
/// (``db::RecordRows::defaults``).
[[nodiscard]] std::map<RecordId, RecordChanges> copies_of(const ShownState& before, const ShownState& after,
                                                          const ReplicatedState& folded,
                                                          const ThisComputer& computer,
                                                          const std::map<std::string, nlohmann::json>& defaults);

}  // namespace seventhslide::sync
