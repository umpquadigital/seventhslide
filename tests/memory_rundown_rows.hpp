#pragma once

// A rundown's rows kept in memory (app::IRundownRows): what a test opens a
// rundown over in place of a service's, with rows it makes itself.

#include "rundown_rows.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

class MemoryRundownRows : public app::IRundownRows {
public:
    /// These rows, in order, as given. A row added later is given the next
    /// id free.
    explicit MemoryRundownRows(std::vector<model::ServiceItem> rows,
                               std::optional<app::RundownHeader> header = app::RundownHeader{})
        : rows_(std::move(rows))
        , header_(std::move(header))
    {
    }

    [[nodiscard]] std::optional<app::RundownHeader> header() override { return header_; }
    [[nodiscard]] std::vector<model::ServiceItem> list() override { return rows_; }
    [[nodiscard]] std::optional<model::ServiceItem> get(std::int64_t item_id) override
    {
        const auto it = find(item_id);
        return it == rows_.end() ? std::nullopt : std::optional(*it);
    }
    /// Its id, which no sync changes here.
    [[nodiscard]] std::string uid_of(std::int64_t item_id) override
    {
        return find(item_id) == rows_.end() ? std::string() : std::to_string(item_id);
    }
    [[nodiscard]] std::optional<std::int64_t> id_of(std::string_view uid) override
    {
        const auto it = std::ranges::find_if(
            rows_, [&](const model::ServiceItem& row) { return std::to_string(row.item_id.value_or(0)) == uid; });
        return it == rows_.end() ? std::nullopt : it->item_id;
    }
    [[nodiscard]] app::AddedRows add(const std::vector<app::RundownRow>& rows,
                                     std::optional<int> at_index) override
    {
        app::AddedRows added;
        auto at = at_index ? std::min(static_cast<std::size_t>(*at_index), rows_.size())
                           : rows_.size();
        for (const auto& row : rows) {
            model::ServiceItem item;
            item.item_id = next_id();
            added.ids.push_back(*item.item_id);
            item.item_type = row.item_type;
            item.data = row.data;
            rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(at++), std::move(item));
        }
        return added;
    }
    [[nodiscard]] bool remove(const std::vector<std::int64_t>& item_ids) override
    {
        if (!std::ranges::all_of(item_ids, [&](auto id) { return find(id) != rows_.end(); })) {
            return false;
        }
        std::erase_if(rows_, [&](const model::ServiceItem& row) {
            return row.item_id && std::ranges::find(item_ids, *row.item_id) != item_ids.end();
        });
        return true;
    }
    void reorder(const std::vector<std::int64_t>& item_ids) override
    {
        std::vector<model::ServiceItem> ordered;
        for (const auto id : item_ids) {
            if (const auto it = find(id); it != rows_.end()) {
                ordered.push_back(*it);
            }
        }
        rows_ = std::move(ordered);
    }
    void replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows) override
    {
        for (const auto& [id, data] : rows) {
            if (const auto it = find(id); it != rows_.end()) {
                it->data = data;
            }
        }
    }

private:
    [[nodiscard]] std::vector<model::ServiceItem>::iterator find(std::int64_t item_id)
    {
        return std::ranges::find_if(rows_,
                                    [&](const model::ServiceItem& row) { return row.item_id == item_id; });
    }
    [[nodiscard]] std::int64_t next_id() const
    {
        std::int64_t most = 0;
        for (const auto& row : rows_) {
            most = std::max(most, row.item_id.value_or(0));
        }
        return most + 1;
    }

    std::vector<model::ServiceItem> rows_;
    std::optional<app::RundownHeader> header_;
};

/// ``rows``, kept in memory, for a rundown to open.
[[nodiscard]] inline std::unique_ptr<app::IRundownRows> memory_rows(std::vector<model::ServiceItem> rows)
{
    return std::make_unique<MemoryRundownRows>(std::move(rows));
}

}  // namespace seventhslide::test
