// The rows of a service in the library (see the header).

#include "service_rows.hpp"

#include <seventhslide/db/record_uids.hpp>

namespace seventhslide::app {

std::optional<RundownHeader> ServiceRows::header()
{
    const auto svc = repo_.get_service(service_id_);
    if (!svc) {
        return std::nullopt;
    }
    return RundownHeader{svc->name, svc->theme_map, svc->audio_fades, false};
}

std::vector<model::ServiceItem> ServiceRows::list()
{
    return repo_.list_items(service_id_);
}

std::optional<model::ServiceItem> ServiceRows::get(std::int64_t item_id)
{
    return repo_.get_item(item_id);
}

std::string ServiceRows::uid_of(std::int64_t item_id)
{
    return db::RecordUids(db_).uid_of("service_items", item_id).value_or(std::string());
}

std::optional<std::int64_t> ServiceRows::id_of(std::string_view uid)
{
    return db::RecordUids(db_).id_of("service_items", uid);
}

AddedRows ServiceRows::add(const std::vector<RundownRow>& rows, std::optional<int> at_index)
{
    db::Transaction tx(db_);
    AddedRows added;
    auto insert_at = at_index;
    for (const auto& row : rows) {
        added.ids.push_back(repo_.add_item(service_id_, row.item_type, row.data, insert_at));
        if (insert_at) {
            ++*insert_at;
        }
    }
    tx.commit();
    return added;
}

bool ServiceRows::remove(const std::vector<std::int64_t>& item_ids)
{
    db::Transaction tx(db_);
    for (const auto id : item_ids) {
        if (!repo_.remove_item(id)) {
            return false;
        }
    }
    tx.commit();
    return true;
}

void ServiceRows::reorder(const std::vector<std::int64_t>& item_ids)
{
    repo_.reorder_items(service_id_, item_ids);
}

void ServiceRows::replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows)
{
    db::Transaction tx(db_);
    for (const auto& [id, data] : rows) {
        repo_.replace_item_data(id, data);
    }
    tx.commit();
}

}  // namespace seventhslide::app
