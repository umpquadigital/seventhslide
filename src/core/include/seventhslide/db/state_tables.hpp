#pragma once

// The tables that keep a synced library's replicated state
// (``sync/state_storage.hpp``). They are no part of the schema
// (``db/schema.hpp``): a library gets them when it is synced here, and loses
// them when it no longer is. None of them syncs.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"

namespace seventhslide::db {

/// Gives ``db`` those it has not, in one transaction.
void create_state_tables(Database& db);
[[nodiscard]] bool has_state_tables(Database& db);
/// Takes them out, with what they hold.
void drop_state_tables(Database& db);

}  // namespace seventhslide::db
