#pragma once

// The rows of a signage program's schedule (IRundownRows): its entries, as
// db::SignageRepository keeps them.
//
// A row added is a library item's copy for the program
// (``signage::copy_for_program``): what only means something in the library
// goes, a song's theme chips and a Freeform item's slides go to the
// program's outputs, and an audio file's fades come along. It plays on the
// program's stack for its content and at its content's starting speed, from
// Now and Forever; the rest of how it plays is ScheduleController's to set. A row reads as its entry
// plays (``signage::play_data``), and its copy is kept without that
// (``signage::content_data``).
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "rundown_rows.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/signage_program.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace seventhslide::app {

class SignageEntryRows final : public IRundownRows {
public:
    /// The library's outputs now: what a copied Freeform item's slides are for.
    using LibraryOutputs = std::function<std::vector<model::OutputConfig>()>;

    /// The entries of the program of uid ``program`` in ``db``, which
    /// outlives this.
    SignageEntryRows(db::Database& db,
                     std::string program,
                     LibraryOutputs library_outputs);

    /// The program's name and audio fades; a schedule's.
    [[nodiscard]] std::optional<RundownHeader> header() override;
    [[nodiscard]] std::vector<model::ServiceItem> list() override;
    [[nodiscard]] std::optional<model::ServiceItem> get(std::int64_t item_id) override;
    [[nodiscard]] std::string uid_of(std::int64_t item_id) override;
    [[nodiscard]] std::optional<std::int64_t> id_of(std::string_view uid) override;
    /// Refused, and none added, for a row that is no entry (a divider), or a
    /// Freeform item with no slides for an output of the program's shape.
    [[nodiscard]] AddedRows add(const std::vector<RundownRow>& rows,
                                std::optional<int> at_index) override;
    [[nodiscard]] bool remove(const std::vector<std::int64_t>& item_ids) override;
    void reorder(const std::vector<std::int64_t>& item_ids) override;
    void replace_data(const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows) override;

    /// The entries, in schedule order.
    [[nodiscard]] std::vector<model::SignageEntry> entries();

private:
    /// The program's id in the library now (a sync may change it).
    [[nodiscard]] std::int64_t program_id();

    db::Database& db_;
    db::SignageRepository repo_;
    std::string program_uid_;
    LibraryOutputs library_outputs_;
};

/// ``entry`` as its row: keyed by the entry's id, its data as it plays.
[[nodiscard]] model::ServiceItem entry_row(const model::SignageEntry& entry);

}  // namespace seventhslide::app
