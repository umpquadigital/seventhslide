#pragma once

// The rows of a service in the library (IRundownRows): its items, as
// db::ServiceRepository keeps them. LibraryController makes one for the
// service a rundown opens (``service_rows``).

#include "rundown_rows.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/service_repository.hpp>

#include <cstdint>

namespace seventhslide::app {

class ServiceRows final : public IRundownRows {
public:
    /// The items of service ``service_id`` in ``db``, which outlives this.
    ServiceRows(db::Database& db, std::int64_t service_id)
        : db_(db)
        , repo_(db)
        , service_id_(service_id)
    {
    }

    /// The service's name, theme picks and audio fades.
    [[nodiscard]] std::optional<RundownHeader> header() override;
    [[nodiscard]] std::vector<model::ServiceItem> list() override;
    [[nodiscard]] std::optional<model::ServiceItem> get(std::int64_t item_id) override;
    [[nodiscard]] std::string uid_of(std::int64_t item_id) override;
    [[nodiscard]] std::optional<std::int64_t> id_of(std::string_view uid) override;
    [[nodiscard]] AddedRows add(const std::vector<RundownRow>& rows,
                                std::optional<int> at_index) override;
    [[nodiscard]] bool remove(const std::vector<std::int64_t>& item_ids) override;
    void reorder(const std::vector<std::int64_t>& item_ids) override;
    [[nodiscard]] std::optional<db::Transaction> begin_change() override;
    void replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows) override;

private:
    db::Database& db_;
    db::ServiceRepository repo_;
    std::int64_t service_id_;
};

}  // namespace seventhslide::app
