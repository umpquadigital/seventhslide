#pragma once

// The signage machines of a library as the Signage page lists them
// (``session.signageMachines.all``), from what the library has of them and
// what the sync says.
//
// Seam: Qt Core.

#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/signage/send.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/update/update_settings.hpp>

#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::app {

/// A machine's status as the sync last heard it.
struct MachineHeard {
    nlohmann::json status;
    /// Connected here now; else heard through ``through`` (a computer's
    /// name), at ``at`` (ISO 8601, UTC).
    bool connected = false;
    std::string through;
    std::string at;
    /// It speaks another protocol: its ``app`` is all its status says.
    bool other_protocol = false;
};

/// How the machine's updates stand, as its status says
/// (``machine::MachineUpdater::status``); empty for nothing said.
[[nodiscard]] QVariantMap machine_update_map(const nlohmann::json& status);
/// How the machine's updates are set, as its status says.
[[nodiscard]] update::UpdateSettings machine_update_settings(const nlohmann::json& status);

/// What the list is made from.
struct SignageMachineSources {
    /// This computer's machine id in the library.
    std::string me;
    std::optional<sync::Members> members;
    /// Each machine heard, by machine.
    std::map<std::string, MachineHeard> heard;
    /// Each machine the library has a row for, by machine.
    std::map<std::string, model::SignageMachine> recorded;
    std::vector<db::SignageProgramRow> programs;
    /// The newest Send to each machine, by machine.
    std::map<std::string, signage::Send> sent;
    /// Whether edition ``edition``, sent to ``machine``, is what this
    /// computer would send it; none while not known.
    std::function<std::optional<bool>(const std::string& machine, const std::string& edition)> up_to_date;
};

struct SignageMachineRow {
    std::string machine;
    std::string name;
    /// What it last said it has.
    model::MachineHardware hardware;
    /// The newest Send to it.
    std::optional<signage::Send> sent;
    /// The program of ``sent``; 0 for none, or none the library has.
    std::int64_t program = 0;
    /// As the page has it (SignageMachinesController::all).
    QVariantMap shown;
};

/// The machines known, by name: on the member list as one, recorded, or
/// heard; none removed from the list.
[[nodiscard]] std::vector<SignageMachineRow> signage_machine_rows(const SignageMachineSources& sources);

}  // namespace seventhslide::app
