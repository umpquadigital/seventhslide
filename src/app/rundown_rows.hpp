#pragma once

// Where a rundown's rows are kept. RundownController reads and writes its
// rows through this alone, whatever keeps them: the library show's are the
// items of the service open in it (ServiceRows, service_rows.hpp); a signage
// program's are the entries of its schedule (SignageEntryRows,
// signage_entry_rows.hpp).
//
// A row is a model::ServiceItem: its type, the copy of what it plays, and for
// a song row the library song it was copied from. Each write is all or
// nothing. What holds the rows says what the rundown is called and what it
// sets for every row (``header``).
//
// Seam: plain C++ (nlohmann/json). Call on the GUI thread.

#include <seventhslide/model/content.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

/// A row to add: of ``item_type``, carrying ``data`` as the type keeps it.
struct RundownRow {
    std::string item_type;
    nlohmann::json data;
};

/// What an add came to: the rows' ids, in order; or, with none added, why
/// not, for people.
struct AddedRows {
    std::vector<std::int64_t> ids;
    std::string refusal;
};

/// What a rundown is, beside its rows.
struct RundownHeader {
    std::string name;
    /// The theme picks it makes for every row (``theme::service_themes_from_json``).
    nlohmann::json theme_map = nlohmann::json::object();
    /// The fades it sets for every audio row (``model::set_service_audio_fades``).
    nlohmann::json audio_fades = nlohmann::json::object();
    /// A signage program's schedule: its rows are entries, which play by
    /// their own times and speeds, with no dividers and no Also play.
    bool schedule = false;
};

class IRundownRows {
public:
    IRundownRows() = default;
    virtual ~IRundownRows() = default;
    IRundownRows(const IRundownRows&) = delete;
    IRundownRows& operator=(const IRundownRows&) = delete;
    IRundownRows(IRundownRows&&) = delete;
    IRundownRows& operator=(IRundownRows&&) = delete;

    /// What the rundown is now; none when what holds it is gone.
    [[nodiscard]] virtual std::optional<RundownHeader> header() = 0;
    /// Every row, in order.
    [[nodiscard]] virtual std::vector<model::ServiceItem> list() = 0;
    /// Row ``item_id``; nullopt when there is none.
    [[nodiscard]] virtual std::optional<model::ServiceItem> get(std::int64_t item_id) = 0;
    /// Row ``item_id``'s uid; empty when there is none.
    [[nodiscard]] virtual std::string uid_of(std::int64_t item_id) = 0;
    /// The id here of the row of uid ``uid``; nullopt when there is none.
    [[nodiscard]] virtual std::optional<std::int64_t> id_of(std::string_view uid) = 0;
    /// Add ``rows`` in order, the first at ``at_index`` (nullopt: after the
    /// last row), all or none: refused for a row this rundown cannot hold.
    /// Throws when they cannot be kept, and then none is.
    [[nodiscard]] virtual AddedRows add(const std::vector<RundownRow>& rows,
                                        std::optional<int> at_index) = 0;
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
