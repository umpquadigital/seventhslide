#pragma once

// A library's signage programs (model::SignageProgram): their settings, their
// outputs and their schedules' entries, in ``signage_programs``,
// ``signage_outputs`` and ``signage_entries``; and its signage machines
// (model::SignageMachine) in ``signage_machines``, each with its
// destinations (``signage_destinations``), and for each program the output
// that drives each of them (``signage_routes``) and what it shows for each
// live source the program names (``signage_sources``); and the Sends to each
// machine, in ``signage_sends`` (``signage/send.hpp`` seals and reads them).
//
// A setting that changes is written alone, to its own column, so two computers
// each changing a different one keep both changes when they sync. A program's
// outputs are saved row by row: a row's uid is its output's id, so an
// output keeps its row however the list is edited. Entries are kept in the
// order the operator sets (``list_order.hpp``).
//
// Seam: Qt SQL via Database; domain types from model::*.

#include "seventhslide/db/database.hpp"
#include "seventhslide/model/signage_machine.hpp"
#include "seventhslide/model/signage_program.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class QVariant;

namespace seventhslide::db {

/// A Send as its row keeps it.
struct SignageSendRow {
    std::string uid;
    std::string machine_id;
    /// As in the Send: when it was made, by its sender's clock, and the
    /// sender's machine id. Kept beside it so the newest is found in SQL.
    std::string sent_at;
    std::string sender;
    /// The Send, sealed by its sender.
    std::string send;
    /// The edition it sends, as JSON (``signage::edition_to_json``); empty
    /// for a Stop, and when not read.
    std::string edition;

    friend bool operator==(const SignageSendRow&, const SignageSendRow&) = default;
};

/// A program as the list of them shows it.
struct SignageProgramRow {
    std::int64_t id = 0;
    std::string uid;
    std::string name;
    std::string created_at;
    std::string time_zone;
    /// As ``model::SignageProgram::auto_send``.
    bool auto_send = false;
    /// How many entries its schedule holds.
    std::int64_t entries = 0;

    [[nodiscard]] bool operator==(const SignageProgramRow&) const = default;
};

class SignageRepository {
public:
    explicit SignageRepository(Database& db) : db_(db) {}

    // --- Programs ---
    /// Store ``program`` as a new program, last in the list, with its outputs
    /// and entries; the ids and uids it has of its own and its entries' are
    /// passed over, and ``created_at`` is now when it has none. Each output's
    /// id must be a program output id (``model::is_program_output_id``) no
    /// output has yet. Returns it as stored.
    [[nodiscard]] model::SignageProgram create_program(model::SignageProgram program);
    /// In the order they were made. Programs made on computers that had not
    /// synced can stand either way round, the same on every computer.
    [[nodiscard]] std::vector<SignageProgramRow> list_programs();
    /// The id here of the program of uid ``uid``; 0, which no program has,
    /// when it is gone.
    [[nodiscard]] std::int64_t program_id(std::string_view uid);
    /// The whole program: its settings, outputs and entries.
    [[nodiscard]] std::optional<model::SignageProgram> get_program(std::int64_t id);
    /// Its settings alone: no outputs or entries.
    [[nodiscard]] std::optional<model::SignageProgram> program_settings(std::int64_t id);
    /// Takes its outputs and entries with it.
    bool delete_program(std::int64_t id);

    void rename_program(std::int64_t id, std::string_view name);
    /// An IANA name, as given.
    void set_time_zone(std::int64_t id, std::string_view time_zone);
    /// The stacks and which take each content type, normalized as the
    /// library's are (``model::normalize_stacks``).
    void set_stacks(std::int64_t id,
                    std::vector<model::StackDef> stacks,
                    model::StackTypeDefaults type_defaults);
    /// Each stack's Loop, by stack id.
    void set_stack_loops(std::int64_t id, const std::map<std::string, bool, std::less<>>& loops);
    void set_mix(std::int64_t id, const library::LibraryMix& mix);
    void set_auto_send(std::int64_t id, bool on);
    /// The programs whose changes are sent by themselves, by uid.
    [[nodiscard]] std::set<std::string> auto_send_programs();

    // --- Outputs ---
    /// Make ``outputs`` program ``program_id``'s, in that order: an output it
    /// had is written only when it changed, one it did not is added, and one
    /// it had that is not in ``outputs`` goes. Refused with
    /// ``std::invalid_argument``, and nothing written, for an output whose id
    /// is not a program output id, that two outputs share, or that another
    /// program's output has.
    void save_outputs(std::int64_t program_id, const std::vector<model::OutputConfig>& outputs);
    [[nodiscard]] std::vector<model::OutputConfig> load_outputs(std::int64_t program_id);

    // --- Entries ---
    /// Add ``entry`` to program ``program_id``'s schedule at ``at_index``
    /// (nullopt: last). Returns it as stored.
    [[nodiscard]] model::SignageEntry add_entry(std::int64_t program_id,
                                                model::SignageEntry entry,
                                                std::optional<int> at_index = std::nullopt);
    bool remove_entry(std::int64_t entry_id);
    /// Put the program's entries in the order of ``ordered_entry_ids``, which
    /// lists every one; only the entries that move are written.
    void reorder_entries(std::int64_t program_id, const std::vector<std::int64_t>& ordered_entry_ids);
    /// Its copy, whole (no merge).
    void replace_entry_data(std::int64_t entry_id, const nlohmann::json& data);
    /// Local ``yyyy-MM-ddTHH:mm:ss``; empty for Now, and Forever.
    void set_entry_times(std::int64_t entry_id, std::string_view starts_at, std::string_view ends_at);
    void set_entry_speed(std::int64_t entry_id, std::int64_t speed_ms);
    /// Entry ``entry_id`` of program ``program_id``; none for no such entry.
    [[nodiscard]] std::optional<model::SignageEntry> get_entry(std::int64_t program_id, std::int64_t entry_id);
    /// In schedule order; entries with the same number by uid, so every
    /// computer lists them alike.
    [[nodiscard]] std::vector<model::SignageEntry> list_entries(std::int64_t program_id);

    // --- Machines ---
    /// Every signage machine the library has a row for, by machine id.
    [[nodiscard]] std::vector<model::SignageMachine> list_machines();
    [[nodiscard]] std::optional<model::SignageMachine> machine(std::string_view machine_id);
    /// Keep ``machine``'s name and hardware, when they differ from its row
    /// (``reported_at`` is written with them); whether anything was written.
    bool record_machine(const model::SignageMachine& machine);
    /// Every machine id with something ``forget_machine`` takes away, in order.
    [[nodiscard]] std::vector<std::string> machines_with_rows();
    /// Take machine ``machine_id``'s row, destinations and Sends away: it is
    /// no longer a member. A program's routes and sources on it are the
    /// program's, and stay.
    void forget_machine(std::string_view machine_id);

    // --- Sends ---
    /// Keep ``row``, and let go of the Sends to its machine older than it
    /// (by ``sent_at``, then ``sender``, then ``uid``).
    void add_send(const SignageSendRow& row);
    /// Let go of the Send of uid ``uid``.
    void remove_send(std::string_view uid);
    /// The newest Send to machine ``machine_id``; none when it was sent none.
    /// ``with_edition``: its edition read too.
    [[nodiscard]] std::optional<SignageSendRow> newest_send(std::string_view machine_id, bool with_edition = true);
    /// The newest Send to each machine sent any, by machine id, without their
    /// editions.
    [[nodiscard]] std::map<std::string, SignageSendRow> newest_sends();

    /// Machine ``machine_id``'s destinations: each a record in the
    /// ``library::DestinationStore`` shape, with its ``id``, in its list's
    /// ``order``, then by label.
    [[nodiscard]] std::vector<nlohmann::json> load_machine_destinations(std::string_view machine_id);
    /// Keep ``record`` (with its ``id``) as one of machine ``machine_id``'s
    /// destinations, in place of the one of that id.
    void save_machine_destination(std::string_view machine_id, const nlohmann::json& record);
    /// Take machine ``machine_id``'s destination ``destination`` away, and
    /// every program's route to it.
    void remove_machine_destination(std::string_view machine_id, std::string_view destination);

    /// Which of program ``program_id``'s outputs drives each of machine
    /// ``machine_id``'s destinations: output id by destination id. A
    /// destination none drives is not named.
    [[nodiscard]] std::map<std::string, std::string> load_routes(std::int64_t program_id,
                                                                std::string_view machine_id);
    /// Make ``routes`` (output id by destination id) program ``program_id``'s
    /// on machine ``machine_id``, in place of what it had. Refused with
    /// ``std::invalid_argument`` for an output the program has not.
    void set_routes(std::int64_t program_id, std::string_view machine_id,
                    const std::map<std::string, std::string>& routes);
    /// The destination records each of program ``program_id``'s outputs has
    /// on machine ``machine_id``, as its routes say, by output id, each
    /// naming the output: what the machine's output host reads. An output
    /// that drives none is not named.
    [[nodiscard]] std::map<std::string, nlohmann::json> load_destinations(std::int64_t program_id,
                                                                         std::string_view machine_id);

    /// What machine ``machine_id`` shows for each live source program
    /// ``program_id``'s entries name, by the source's key
    /// (``model::live_source_key``).
    [[nodiscard]] std::map<std::string, nlohmann::json> load_sources(std::int64_t program_id,
                                                                    std::string_view machine_id);
    /// Show ``data`` (the machine's own source, ``model::live_item_data``'s
    /// shape) for source ``source`` of program ``program_id`` on machine
    /// ``machine_id``; null takes it away.
    void set_source(std::int64_t program_id, std::string_view machine_id, std::string_view source,
                    const nlohmann::json& data);

private:
    /// Store ``entry`` as program ``program_id``'s, numbered ``order``.
    [[nodiscard]] model::SignageEntry insert_entry(std::int64_t program_id,
                                                   model::SignageEntry entry,
                                                   std::int64_t order);
    /// Write ``value`` to program ``id``'s ``column``.
    void set_column(std::int64_t id, const char* column, const QVariant& value);

    Database& db_;
};

}  // namespace seventhslide::db
