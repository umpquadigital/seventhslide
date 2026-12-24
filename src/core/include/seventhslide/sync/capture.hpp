#pragma once

// Capture: what this computer's user did since its last sync, as the changes
// of a change file, told from the rows alone. The rows were left as the
// projection of the state (``sync/projection.hpp``), so what differs from it
// is what was done.
//
// What went is found first. The records shown with no row, and what the state
// has in them, are one delete. The rest is compared with what is shown less
// that delete, as that is what the app's delete left on the screen: a reference
// SQLite or the app cleared with it says nothing. A row the state does not show
// is a create, with every field; in one it shows, each field that differs is
// written. A reference in a JSON column that is hidden, its record not being
// shown, is put back into what is written: its user never took it out.
//
// Only the difference is seen, never the acts: a thing done and undone between
// two syncs is not sent.
//
// Seam: nlohmann/json; what refers to what is db's (``db/sync_tables.hpp``).

#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// The rows a capture compares, read all at once (``sync/rows.hpp``).
struct RowsRead {
    /// Each record compared, with its document; nullopt for one with no row.
    /// Of one the state does not show, the document holds its parts too. A
    /// record not here reads as the state shows it.
    std::map<RecordId, std::optional<nlohmann::json>> records;
    /// By table, what a new record of it holds (``db::RecordRows::defaults``).
    std::map<std::string, nlohmann::json> defaults;
    /// Records the state does not show whose rows their user did not make:
    /// kept for a record left in them, or hidden by this computer's own
    /// changes and edited since (``LeftRecords``). What differs in one is
    /// written, and it is never created.
    std::set<RecordId> not_made;
};

/// Reads into a state the contexts the rules ask for of some records
/// (``StateStorage::load_contexts``).
using LoadContexts = std::function<void(ReplicatedState&, const std::set<RecordId>&)>;

/// What the rows say was done since ``state``, which ``view`` is of, as the
/// file ``file`` with ``counter``; nullopt when that is nothing. The values of
/// the records compared were read. The media files it declares are the caller's
/// to add.
[[nodiscard]] std::optional<FileChanges> capture(const ReplicatedState& state, const StateView& view,
                                                 const RowsRead& rows, const FileId& file, std::int64_t counter,
                                                 const LoadContexts& load_contexts);

/// ``changes`` in files of about ``bytes`` at most, each a number and a counter
/// above the one before; a record is never cut in two. They are folded in all
/// together (``FileChanges::last``).
[[nodiscard]] std::vector<FileChanges> split(FileChanges changes, std::size_t bytes);

}  // namespace seventhslide::sync
