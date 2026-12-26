#include "seventhslide/sync/copies.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/projection.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// How old the id ``machine`` of ``computer`` is, from 0; nullopt for another's.
std::optional<std::ptrdiff_t> age_of(const ThisComputer& computer, const std::string& machine)
{
    const auto it = std::ranges::find(computer.machines, machine);
    return it != computer.machines.end() ? std::optional(it - computer.machines.begin()) : std::nullopt;
}

/// The write ``field`` of ``id`` reads; null when none does.
const FieldWrite* write_read(const ShownState& shown, const RecordId& id, const std::string& field)
{
    if (db::column_reference(id.table, field) != nullptr) {
        const auto& owner = shown.view.records.at(id).owners.at(field);
        const auto read = owner ? json(*owner) : json(nullptr);
        const auto kept = kept_owner_writes(shown.state, shown.state.records.at(id), field);
        const auto it = std::ranges::find(kept, read, &FieldWrite::value);
        return it != kept.end() ? *it : nullptr;
    }
    const auto& fields = shown.state.values.at(id).fields;
    const auto it = fields.find(field);
    return it != fields.end() ? &it->second : nullptr;
}

/// Whether ``computer`` deleted ``record`` after it wrote ``write``.
bool deleted_since(const RecordState& record, const WrittenBy& write, const ThisComputer& computer)
{
    const std::pair wrote(age_of(computer, write.file.machine), write.file.sequence);
    return std::ranges::any_of(record.deleted_by, [&](const auto& deleted) {
        const auto age = age_of(computer, deleted.first.machine);
        return age && std::pair(age, deleted.first.sequence) > wrote;
    });
}

/// ``document`` as what a file that creates it says.
RecordChanges create_of(const RecordId& id, const json& document)
{
    RecordChanges out;
    out.created = true;
    for (const auto& [field, value] : document.items()) {
        if (!db::is_word_list(id.table, field)) {
            out.fields[field] = {value};
        } else if (const auto words = words_in(value); !words.empty()) {
            out.words[field] = {{words.begin(), words.end()}, {}, words};
        }
    }
    return out;
}

/// The fields and owners of ``id`` that ``state`` holds writes of.
std::vector<std::string> written_in(const ReplicatedState& state, const RecordId& id)
{
    std::vector<std::string> out;
    std::ranges::copy(state.records.at(id).owners | std::views::keys, std::back_inserter(out));
    std::ranges::copy(state.values.at(id).fields | std::views::keys, std::back_inserter(out));
    return out;
}

/// The writes of ``computer`` that lost to one in ``folded``, by record: the
/// last of each.
std::map<RecordId, WrittenBy> last_lost(const ShownState& before, const ShownState& after,
                                        const ReplicatedState& folded, const ThisComputer& computer)
{
    // New here, and its writer did not know of ``mine``.
    const auto beat = [&](const FieldWrite& now, const FieldWrite& mine) {
        return !saw(before.state.absorbed, now.by.file)
               && !saw(after.state.contexts.at(now.by.file), mine.by.file);
    };
    std::map<RecordId, WrittenBy> out;
    for (const auto& [id, record] : folded.records) {
        if (!before.view.shows(id)) {
            continue;
        }
        for (const auto& field : written_in(folded, id)) {
            if (!db::keeps_both(id.table, field)) {
                continue;
            }
            const auto* mine = write_read(before, id, field);
            const auto* now = write_read(after, id, field);
            if (mine == nullptr || !age_of(computer, mine->by.file.machine) || now == nullptr || !beat(*now, *mine)
                || same_value(id, field, now->value, mine->value)
                || deleted_since(before.state.records.at(id), mine->by, computer)) {
                continue;
            }
            auto& last = out.try_emplace(id, mine->by).first->second;
            last = std::max(last, mine->by);
        }
    }
    return out;
}

}  // namespace

std::map<RecordId, RecordChanges> copies_of(const ShownState& before, const ShownState& after,
                                            const ReplicatedState& folded, const ThisComputer& computer,
                                            const std::map<std::string, json>& defaults)
{
    std::map<RecordId, RecordChanges> out;
    for (const auto& [id, lost] : last_lost(before, after, folded, computer)) {
        const RecordId copy{id.table, crypto::sha256_hex("copy " + id.table + " " + id.key + " "
                                                         + std::to_string(lost.counter) + " " + lost.file.machine)
                                          .substr(0, 32)};
        if (after.state.records.contains(copy)) {
            continue;
        }
        const std::string name_field(db::copy_name_field(id.table));
        auto document = projected(before.state, before.view, id, defaults.at(id.table));
        const auto* name = document.at(name_field).get_ptr<const std::string*>();
        document[name_field] = (name != nullptr ? *name : std::string()) + " (from " + computer.name + ")";
        out.emplace(copy, create_of(copy, document));
    }
    return out;
}

}  // namespace seventhslide::sync
