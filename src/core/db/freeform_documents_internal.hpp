#pragma once

// Every Freeform document a library keeps: its own Freeform items' and the
// copies of them that service rows and signage entries hold
// (``k_item_data_tables``). Anything that looks for, or repoints, a file a
// document names walks them all through here. Rows of JSON read in full are
// written back by ``write_rows``, whatever they hold.
// Internal to src/core/db.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

#include <QString>

namespace seventhslide::db {

/// ``visit(doc)`` for every Freeform document: each item table's Freeform
/// copies, then the library's Freeform items. A row whose JSON does not read
/// is walked as an empty object.
void for_each_freeform_document(Database& db,
                                const std::function<void(const nlohmann::json& doc)>& visit);

/// ``edit(doc)`` for every Freeform document, in the same order; ``edit``
/// says whether it changed ``doc``. Each table is read in full, then each row
/// whose document changed is written back whole, by one statement prepared
/// for that table. Returns how many rows were written.
std::size_t edit_freeform_documents(Database& db,
                                    const std::function<bool(nlohmann::json& doc)>& edit);

/// Write each of ``rows`` (an id and its new JSON) with ``sql``, prepared once
/// and not at all for no rows. A failure is a DatabaseError with ``context``.
void write_rows(Database& db, const QString& sql,
                const std::vector<std::pair<qint64, nlohmann::json>>& rows, std::string_view context);

}  // namespace seventhslide::db
