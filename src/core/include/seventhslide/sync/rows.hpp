#pragma once

// The rows of a library as a capture reads them (``sync/capture.hpp``), and
// which of them it has to.
//
// The rows are as the projection left them but where the triggers put a mark
// (``db/sync_outbox.hpp``). A row taken by its owner's CASCADE leaves none, so
// the mark of a record that is gone stands for all it owned too.
//
// Which rows the projection wrote otherwise than the state shows them is kept
// beside them, in ``sync_placed``, written in the transaction that writes them:
// a row for each record, its owners as a JSON object. It is this computer's own
// and is never sent. The table is the caller's to make.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/sync/capture.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <set>

namespace seventhslide::sync {

/// The records marked, every one of a table marked as a whole, and all that the
/// state has in one of those with no row.
[[nodiscard]] std::set<RecordId> records_to_compare(db::Database& db, const StateView& view);

/// Every record shown or with a row: what a capture that trusts no mark
/// compares, with all the state has in one of those with no row.
[[nodiscard]] std::set<RecordId> every_record(db::Database& db, const StateView& view);

/// The rows placed, as the last projection left them.
[[nodiscard]] PlacedRows read_placed(db::Database& db);
/// Keeps ``placed`` in place of those there.
void save_placed(db::Database& db, const PlacedRows& placed);

/// ``records``' rows and those placed, for ``capture``;
/// ``RowsRead::hidden_by_own`` is the caller's.
[[nodiscard]] RowsRead read_rows(db::Database& db, const StateView& view, const std::set<RecordId>& records);

}  // namespace seventhslide::sync
