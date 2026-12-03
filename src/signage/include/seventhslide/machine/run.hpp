#pragma once

// ``seventhslide --signage ...``: where ``main`` goes when asked for a signage
// machine (``asks_for_signage``), after the steps every renderer needs and
// before the operator window exists. Without a command it makes a
// ``QGuiApplication`` and runs the machine with its screens; ``join``,
// ``status``, ``leave`` and ``quit`` ask the one running with the same data
// folder, over its control socket, under a ``QCoreApplication``. ``quit``
// waits until that process has ended: what a service stopping it runs.
//
//   seventhslide --signage [--data DIR] [--port N] [--name NAME]
//   seventhslide --signage join CODE [--data DIR]
//   seventhslide --signage status [--data DIR]
//   seventhslide --signage leave [--data DIR]
//   seventhslide --signage quit [--data DIR]
//
// Its data folder is ``--data``, else ``signage-machine`` in this user's
// SeventhSlide folder: never the operator's own, whose libraries are another
// computer's say.
//
// Seam: Qt Gui, Qt Qml.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::machine {

/// Whether the command line asks for a signage machine: ``--signage`` first.
[[nodiscard]] bool asks_for_signage(int argc, char** argv);

/// What the command line says, after ``--signage``.
struct SignageCommandLine {
    /// "" to run the machine; "join", "status", "leave", "quit" or "help".
    std::string command;
    /// What follows the command: the invite.
    std::vector<std::string> args;
    std::optional<std::filesystem::path> data;
    std::optional<std::uint16_t> port;
    std::string name;
};

/// ``args`` (what follows ``--signage``) read; throws ``std::invalid_argument``
/// in words for the person typing, for what is not a command line.
[[nodiscard]] SignageCommandLine read_signage_command_line(const std::vector<std::string>& args);

/// The folder a machine keeps its data in, as the command line says.
[[nodiscard]] std::filesystem::path signage_data_folder(const SignageCommandLine& cl);

/// The exit status: 0 for done, 1 for not done (why is printed), 2 for a
/// command line that is not one.
[[nodiscard]] int run(int argc, char** argv);

/// Set by the service that runs the machine: it starts the program again
/// when it ends (packaging/linux/signage).
inline constexpr const char* k_kept_running_variable = "SEVENTHSLIDE_SIGNAGE_SERVICE";
/// Whether such a service runs this program.
[[nodiscard]] bool kept_running();

}  // namespace seventhslide::machine
