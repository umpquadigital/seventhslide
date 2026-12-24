// The rows of a signage program's schedule (see the header).

#include "signage_entry_rows.hpp"

#include "refusals.hpp"

#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/signage/copy.hpp>
#include <seventhslide/signage/schedule.hpp>

#include <algorithm>
#include <utility>

namespace seventhslide::app {

model::ServiceItem entry_row(const model::SignageEntry& entry)
{
    model::ServiceItem row;
    row.item_id = entry.id;
    row.item_type = entry.item_type;
    row.data = signage::play_data(entry);
    return row;
}

SignageEntryRows::SignageEntryRows(db::Database& db,
                                   std::string program,
                                   LibraryOutputs library_outputs)
    : db_(db)
    , repo_(db)
    , program_uid_(std::move(program))
    , library_outputs_(std::move(library_outputs))
{
}

std::int64_t SignageEntryRows::program_id()
{
    return repo_.program_id(program_uid_);
}

std::optional<RundownHeader> SignageEntryRows::header()
{
    const auto program = repo_.program_settings(program_id());
    if (!program) {
        return std::nullopt;
    }
    return RundownHeader{program->name, nlohmann::json::object(), nlohmann::json::object(), true};
}

std::vector<model::SignageEntry> SignageEntryRows::entries()
{
    return repo_.list_entries(program_id());
}

std::vector<model::ServiceItem> SignageEntryRows::list()
{
    std::vector<model::ServiceItem> out;
    for (const auto& entry : entries()) {
        out.push_back(entry_row(entry));
    }
    return out;
}

std::optional<model::ServiceItem> SignageEntryRows::get(std::int64_t item_id)
{
    const auto entry = repo_.get_entry(program_id(), item_id);
    return entry ? std::optional(entry_row(*entry)) : std::nullopt;
}

std::string SignageEntryRows::uid_of(std::int64_t item_id)
{
    return db::RecordUids(db_).uid_of("signage_entries", item_id).value_or(std::string());
}

std::optional<std::int64_t> SignageEntryRows::id_of(std::string_view uid)
{
    return db::RecordUids(db_).id_of("signage_entries", uid);
}

AddedRows SignageEntryRows::add(const std::vector<RundownRow>& rows, std::optional<int> at_index)
{
    db::Transaction tx(db_);
    const auto id = program_id();
    const auto program = repo_.program_settings(id);
    if (!program) {
        return {{}, refusal::program_gone().toStdString()};
    }
    const auto outputs = repo_.load_outputs(id);
    const auto library = library_outputs_ ? library_outputs_() : std::vector<model::OutputConfig>{};
    AddedRows added;
    auto insert_at = at_index;
    for (const auto& row : rows) {
        auto copy = signage::copy_for_program(row.item_type, row.data, library, outputs);
        if (!copy.data) {
            // Nothing is kept: the transaction rolls back.
            return {{}, copy.refusal};
        }
        model::SignageEntry entry;
        entry.item_type = row.item_type;
        entry.data = std::move(*copy.data);
        entry.data["stack_id"] = model::resolve_stack_id(program->stacks, program->stack_type_defaults,
                                                         {}, {}, row.item_type);
        entry.speed_ms = signage::default_speed_ms(row.item_type);
        added.ids.push_back(repo_.add_entry(id, std::move(entry), insert_at).id);
        if (insert_at) {
            ++*insert_at;
        }
    }
    tx.commit();
    return added;
}

bool SignageEntryRows::remove(const std::vector<std::int64_t>& item_ids)
{
    const auto have = entries();
    const auto here = [&](std::int64_t id) {
        return std::ranges::find(have, id, &model::SignageEntry::id) != have.end();
    };
    if (!std::ranges::all_of(item_ids, here)) {
        return false;
    }
    db::Transaction tx(db_);
    for (const auto id : item_ids) {
        if (!repo_.remove_entry(id)) {
            return false;
        }
    }
    tx.commit();
    return true;
}

void SignageEntryRows::reorder(const std::vector<std::int64_t>& item_ids)
{
    repo_.reorder_entries(program_id(), item_ids);
}

void SignageEntryRows::replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows)
{
    db::Transaction tx(db_);
    for (const auto& [id, data] : rows) {
        repo_.replace_entry_data(id, signage::content_data(data));
    }
    tx.commit();
}

}  // namespace seventhslide::app
