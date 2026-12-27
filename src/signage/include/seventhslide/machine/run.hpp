#pragma once

// ``seventhslide --signage ...``: where ``main`` goes when asked for a signage
// machine (``--signage`` as the first argument), after the steps every
// renderer needs and before the operator window exists. Without a command it
// makes a ``QGuiApplication`` and runs the machine with its screens; ``join``,
// ``status``, ``leave`` and ``quit`` ask the one running with the same data
// folder (``--data``, which they take too), over its control socket, under a
// ``QCoreApplication``. ``quit`` waits until that process has ended: what a
// service stopping it runs.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::machine {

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

/// The exit status: 0 for done, 1 for not done (why is printed), 2 for a
/// command line that is not one.
[[nodiscard]] int run(int argc, char** argv);

/// Whether a service runs this program and starts it again when it ends
/// (packaging/linux/signage).
[[nodiscard]] bool kept_running();

}  // namespace seventhslide::machine
