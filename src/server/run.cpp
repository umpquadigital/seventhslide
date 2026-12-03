#include "seventhslide/server/run.hpp"

#include "commands.hpp"
#include "seventhslide/platform/quit_on_signals.hpp"
#include "seventhslide/server/command_line.hpp"
#include "seventhslide/server/config_screen.hpp"
#include "seventhslide/server/data_folder.hpp"
#include "seventhslide/server/server.hpp"
#include "seventhslide/version.hpp"
#include "terminal.hpp"

#include <QCoreApplication>
#include <QLoggingCategory>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace seventhslide::server {
namespace {

/// ``args`` as typed again, with the data folder said, for a person to run as is.
std::string command_again(const std::vector<std::string>& args, const std::filesystem::path& data)
{
    std::string out;
    for (const auto& arg : args) {
        const bool plain = !arg.empty() && arg.find_first_of(" \t\"'\\$") == std::string::npos;
        out += (out.empty() ? "" : " ") + (plain ? arg : "\"" + arg + "\"");
    }
    if (std::ranges::find(args, "--data") == args.end()) {
        out += " --data \"" + data.string() + "\"";
    }
    return out;
}

int serve(const CommandLine& cl)
{
    // A line a log keeps on its own: when, and what.
    qSetMessagePattern(QStringLiteral(
        "%{time yyyy-MM-dd hh:mm:ss} %{if-warning}warning: %{endif}%{if-critical}error: %{endif}%{message}"));
    ServerOptions options;
    options.data = cl.data;
    options.port = cl.port;
    options.addresses = cl.addresses;
    options.name = cl.name;
    options.discovery = !cl.no_discovery;
    std::unique_ptr<Server> server;
    try {
        server = std::make_unique<Server>(std::move(options));
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    platform::quit_on_signals();
    const int status = QCoreApplication::exec();
    server.reset();
    std::cerr << "The server stopped.\n";
    return status;
}

}  // namespace

int run(int argc, char** argv)
{
#if defined(__GLIBC__)
    // A thread for each library held: the C library would keep memory for
    // each (30 libraries: 900 MB at the peak, rather than 200). A few pools,
    // shared, before any thread starts; MALLOC_ARENA_MAX still decides.
    if (std::getenv("MALLOC_ARENA_MAX") == nullptr) {
        (void)mallopt(M_ARENA_MAX, 4);
    }
#endif
    use_parent_console();
    // Read before Qt sees them: Qt takes some arguments for itself.
    const std::vector<std::string> args(argv + 2, argv + argc);
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("SeventhSlide"));
    QCoreApplication::setOrganizationName(QStringLiteral("SeventhSlide"));
    QCoreApplication::setApplicationVersion(QString::fromUtf8(seventhslide::version_string()));

    CommandLine cl;
    try {
        cl = parse_command_line(args);
    } catch (const std::invalid_argument& ex) {
        std::cerr << ex.what() << "\n\n" << usage();
        return 2;
    } catch (const std::runtime_error& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    // Not for running it: a container's root may well run it on a folder it was
    // handed.
    if (cl.command != Command::Help && cl.command != Command::Run) {
        const bool writes = cl.command == Command::Config || cl.command == Command::Settings;
        if (const auto why = user_refused(cl.data, writes, command_again(args, cl.data))) {
            std::cerr << *why << '\n';
            return 1;
        }
    }
    switch (cl.command) {
    case Command::Help:
        std::cout << usage();
        return 0;
    case Command::Run:
        return serve(cl);
    case Command::Config:
        if (!has_terminal()) {
            std::cerr << "The settings screen needs a terminal. For a script, every part of it is a "
                         "command: see seventhslide --server help.\n";
            return 2;
        }
        return run_config_screen(cl.data);
    case Command::Join:
    case Command::Status:
    case Command::Sync:
    case Command::Admin:
    case Command::Address:
    case Command::Leave:
    case Command::Settings:
        break;
    }
    return run_command(cl);
}

}  // namespace seventhslide::server
