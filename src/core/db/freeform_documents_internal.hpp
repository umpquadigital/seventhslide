#pragma once

// Every Freeform document a library keeps: its own Freeform items' and the
// copies of them that service rows and signage entries hold
// (``k_item_data_tables``). Anything that looks for, or repoints, a file a
// document names walks them all through here.
// Internal to src/core/db.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>

namespace seventhslide::db {

/// ``visit(doc)`` for every Freeform document: each item table's Freeform
/// copies, then the library's Freeform items. A row whose JSON does not read
/// is walked as an empty object.
void for_each_freeform_document(Database& db,
                                const std::function<void(const nlohmann::json& doc)>& visit);

/// ``edit(doc)`` for every Freeform document, in the same order; ``edit``
/// says whether it changed ``doc``, and the rows it changed are written back
/// (``edit_json_rows``). Returns how many were.
std::size_t edit_freeform_documents(Database& db,
                                    const std::function<bool(nlohmann::json& doc)>& edit);

}  // namespace seventhslide::db
