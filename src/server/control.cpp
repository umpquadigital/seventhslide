#include "seventhslide/server/control.hpp"

#include "seventhslide/server/server.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::server {
namespace {

using nlohmann::json;

json failure(const std::string& why)
{
    return {{"ok", false}, {"error", why}};
}

}  // namespace

QString control_name(const std::filesystem::path& data)
{
    return link::local_control_name(data, "seventhslide-server");
}

Control::Control(Server& server, QObject* parent)
    : QObject(parent), server_(server),
      local_([this](const json& request, std::function<void(json)> reply) { answer(request, reply); })
{
}

void Control::listen(const std::filesystem::path& data)
{
    // This server holds the data folder's lock (``data_folder_lock``), so a
    // socket left there is from one that stopped without tidying up. The lock
    // keeps a second server out only where the filesystem's locks reach every
    // computer that uses the folder (docs/SERVER.md): a second on another
    // computer sharing it without them would remove this socket for its own.
    try {
        local_.listen(control_name(data));
    } catch (const std::exception& ex) {
        throw std::runtime_error(std::string("The server could not open its socket for the commands: ")
                                 + ex.what());
    }
}

void Control::answer(const json& request, const std::function<void(json)>& reply)
{
    if (!request.is_object() || !request.contains("command") || !request["command"].is_string()) {
        reply(failure("That is not a request this server knows."));
        return;
    }
    const auto command = request["command"].get<std::string>();
    if (command == "status") {
        reply(server_.status());
        return;
    }
    if (command == "join") {
        const auto code = request.find("code");
        if (code == request.end() || !code->is_string()) {
            reply(failure("Give the invite."));
            return;
        }
        server_.join(code->get<std::string>(), reply);
        return;
    }
    if (command == "sync") {
        server_.sync_now();
        reply({{"ok", true}});
        return;
    }
    if (command == "settings") {
        const auto changes = request.find("set");
        reply(changes != request.end() ? server_.set_settings(*changes) : server_.settings());
        return;
    }
    const auto library = request.find("library");
    if (library == request.end() || !library->is_string()) {
        reply(failure("Name the library."));
        return;
    }
    const auto choice = choose_library(server_.library_uids(), library->get<std::string>());
    if (!choice.error.empty()) {
        reply(failure(choice.error));
        return;
    }
    if (command == "admin") {
        server_.admin(choice.uid, request, reply);
        return;
    }
    if (command == "address") {
        const auto computer = request.find("computer");
        if (computer == request.end() || !computer->is_string()) {
            reply(failure("Name the computer."));
            return;
        }
        std::optional<std::vector<std::string>> addresses;
        if (const auto it = request.find("addresses"); it != request.end()) {
            if (!it->is_array() || !std::ranges::all_of(*it, [](const json& a) { return a.is_string(); })) {
                reply(failure("Addresses are a list of them."));
                return;
            }
            addresses = it->get<std::vector<std::string>>();
        }
        reply(server_.reach_at(choice.uid, computer->get<std::string>(), addresses));
        return;
    }
    if (command == "leave") {
        reply(server_.leave(choice.uid));
        return;
    }
    reply(failure("That is not a request this server knows."));
}

json ask_server(const std::filesystem::path& data, const json& request, int timeout_ms)
{
    try {
        return link::ask_local(control_name(data), request, timeout_ms);
    } catch (const link::NobodyListening&) {
        throw NoServer("No SeventhSlide server is running with the data folder " + data.string()
                       + ". Start it with: seventhslide --server --data \"" + data.string() + "\"");
    } catch (const std::exception&) {
        throw std::runtime_error("The server did not answer. Its log may say why.");
    }
}

}  // namespace seventhslide::server
