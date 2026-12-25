#include "seventhslide/sync/projection.hpp"

#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"

#include <optional>
#include <set>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// The JSON ``value``, a column's text, holds, less its empty lists of
/// references; nullopt for what is not JSON.
std::optional<json> json_value(const RecordId& id, std::string_view field, const json& value)
{
    if (!value.is_string()) {
        return std::nullopt;
    }
    const auto text = without_names(id, field, value, [](const RecordId&) { return true; });
    return seventhslide::json::parse_limited(text.get_ref<const std::string&>(), seventhslide::json::k_max_depth);
}

}  // namespace

json projected(const ReplicatedState& state, const StateView& view, const RecordId& id, const json& defaults)
{
    auto out = defaults;
    for (const auto& [field, otherwise] : defaults.items()) {
        if (auto value = read_field(state, view, id, field)) {
            out[field] = std::move(*value);
        }
        out[field] = db::with_own_id(id.table, id.key, field, std::move(out[field]));
    }
    return out;
}

json written_as(const ReplicatedState& state, const StateView& view, const PlacedRows& placed, const RecordId& id,
                const json& defaults)
{
    auto out = projected(state, view, id, defaults);
    if (const auto it = placed.find(id); it != placed.end()) {
        for (const auto& [field, owner] : it->second) {
            out[field] = owner ? json(*owner) : json(nullptr);
        }
    }
    return out;
}

bool same_value(const RecordId& id, std::string_view field, const json& a, const json& b)
{
    if (a == b) {
        return true;
    }
    if (db::is_word_list(id.table, field)) {
        return words_in(a) == words_in(b);
    }
    if (!db::is_json_column(id.table, field)) {
        return false;
    }
    const auto left = json_value(id, field, a);
    return left && left == json_value(id, field, b);
}

std::vector<std::string> words_in(const json& list)
{
    std::vector<std::string> out;
    const auto* text = list.get_ptr<const std::string*>();
    const auto parsed = text != nullptr ? seventhslide::json::parse_limited(*text, seventhslide::json::k_max_depth)
                                        : std::nullopt;
    if (!parsed || !parsed->is_array()) {
        return out;
    }
    std::set<std::string_view> listed;
    for (const auto& word : *parsed) {
        if (word.is_string() && listed.insert(word.get_ref<const std::string&>()).second) {
            out.push_back(word.get<std::string>());
        }
    }
    return out;
}

}  // namespace seventhslide::sync
