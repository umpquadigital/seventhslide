#pragma once

// Which records a sync's changes from other computers went into, by table:
// what a window showing the library reads again, and no more. A record is
// named by its key, as the outbox names it (``db/sync_outbox.hpp``): a song's
// uid, an app setting's key.

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

class Changed {
public:
    /// Record ``key`` of ``table``.
    void add(std::string_view table, std::string_view key) { tables_[std::string(table)].emplace(key); }

    /// What ``other`` names too.
    void add(const Changed& other)
    {
        for (const auto& [table, keys] : other.tables_) {
            tables_[table].insert(keys.begin(), keys.end());
        }
    }

    [[nodiscard]] bool empty() const noexcept { return tables_.empty(); }
    [[nodiscard]] bool touches(std::string_view table) const { return tables_.contains(table); }
    /// The records changed in ``table``, by key.
    [[nodiscard]] const std::set<std::string>& keys(std::string_view table) const
    {
        static const std::set<std::string> none;
        const auto it = tables_.find(table);
        return it != tables_.end() ? it->second : none;
    }
    /// The tables touched, in name order.
    [[nodiscard]] std::vector<std::string> tables() const
    {
        std::vector<std::string> out;
        out.reserve(tables_.size());
        for (const auto& [table, keys] : tables_) {
            out.push_back(table);
        }
        return out;
    }

private:
    std::map<std::string, std::set<std::string>, std::less<>> tables_;
};

}  // namespace seventhslide::sync
