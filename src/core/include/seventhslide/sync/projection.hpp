#pragma once

// The projection: the rows a library shows of its replicated state, each
// shown record as its document (``db/sync_records.hpp``). A function of the
// state alone, so computers with the same files hold the same rows. A change
// made here is what differs from it.
//
// A field is as the rules read it (``read_field``), and one no write set holds
// the schema's default. A table's part (a Bible's verses) is not in the
// document: the state holds its fingerprint (``read_field`` gives it).
//
// Seam: nlohmann/json; which columns hold JSON is db's.

#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// What record ``id`` holds, shown or not, as ``view`` reads it.
/// ``defaults`` are its table's (``db::RecordRows::defaults``). Throws
/// ``std::logic_error`` when the record's values were not read.
[[nodiscard]] nlohmann::json projected(const ReplicatedState& state, const StateView& view, const RecordId& id,
                                       const nlohmann::json& defaults);

/// Whether ``a`` and ``b`` say the same in ``field`` of record ``id``: JSON
/// however it is written, a list of references that is empty as one that is
/// not there, and a list of words word for word. JSON that does not parse is
/// text.
[[nodiscard]] bool same_value(const RecordId& id, std::string_view field, const nlohmann::json& a,
                              const nlohmann::json& b);

/// The words of a list as a document holds it (JSON text), each once; none for
/// anything else.
[[nodiscard]] std::vector<std::string> words_in(const nlohmann::json& list);

}  // namespace seventhslide::sync
