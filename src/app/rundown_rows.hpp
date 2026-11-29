#pragma once

// Where a rundown's rows are kept. RundownController reads and writes its
// rows through this alone, whatever keeps them: the library show's are the
// items of the service open in it (ServiceRows, service_rows.hpp).
//
// A row is a model::ServiceItem: its type, the copy of what it plays, and for
// a song row the library song it was copied from. Each write is all or
// nothing.
//
// Seam: plain C++ (nlohmann/json). Call on the GUI thread.

#include <seventhslide/model/content.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

/// A row to add: of ``item_type``, carrying ``data`` as the type keeps it; a
/// song row names the library song it copies.
struct RundownRow {
    std::string item_type;
    nlohmann::json data;
    std::optional<std::int64_t> song_id;
};

class IRundownRows {
public:
    IRundownRows() = default;
    virtual ~IRundownRows() = default;
    IRundownRows(const IRundownRows&) = delete;
    IRundownRows& operator=(const IRundownRows&) = delete;
    IRundownRows(IRundownRows&&) = delete;
    IRundownRows& operator=(IRundownRows&&) = delete;

    /// Every row, in order.
    [[nodiscard]] virtual std::vector<model::ServiceItem> list() = 0;
    /// Row ``item_id``; nullopt when there is none.
    [[nodiscard]] virtual std::optional<model::ServiceItem> get(std::int64_t item_id) = 0;
    /// Add ``rows`` in order, the first at ``at_index`` (nullopt: after the
    /// last row). Throws when they cannot be kept, and then none is.
    virtual void add(const std::vector<RundownRow>& rows, std::optional<int> at_index) = 0;
    /// Take rows ``item_ids`` out. False, and none taken, when one is not a
    /// row. Throws when they cannot be taken out, and then none is.
    [[nodiscard]] virtual bool remove(const std::vector<std::int64_t>& item_ids) = 0;
    /// Put the rows in the order of ``item_ids``, which names each once.
    virtual void reorder(const std::vector<std::int64_t>& item_ids) = 0;
    /// Keep each row's new data. Throws when it cannot be kept, and then none
    /// is.
    virtual void replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows) = 0;
};

}  // namespace seventhslide::app
