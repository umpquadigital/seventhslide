#pragma once

// A signage machine as the tests run it: on this computer's loopback,
// saying the hardware a test gives it, joined by an invite.

#include "link_test_helpers.hpp"
#include "server_test_helpers.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/machine/machine.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::test::signage_machine {

/// A machine's hardware, as a test has it say.
inline seventhslide::model::MachineHardware screens(int count)
{
    seventhslide::model::MachineHardware out;
    for (int i = 1; i <= count; ++i) {
        out.displays.push_back({"serial:" + std::to_string(i), "Screen " + std::to_string(i), 1920, 1080});
    }
    out.sound = {{"hdmi-0", "HDMI"}};
    out.ndi = {"STUDIO (Camera 1)"};
    return out;
}

/// A machine in ``dir``, on this computer's loopback, saying ``hardware``.
inline seventhslide::machine::MachineOptions options_in(const std::filesystem::path& dir,
                                                      const seventhslide::model::MachineHardware* hardware, bool discovery = true)
{
    seventhslide::machine::MachineOptions o;
    o.data = dir;
    o.listen = QHostAddress::LocalHost;
    o.port = 0;
    o.name = "Lobby screen";
    o.control = false;
    o.discovery = discovery;
    o.discovery_options.port = 0;
    o.discovery_options.targets = {{QHostAddress::LocalHost, 9}};
    // Often, so the others hear it, and answer, at once.
    o.discovery_options.interval_ms = 300;
    o.hardware = [hardware] { return *hardware; };
    return o;
}

/// Join ``machine`` by ``code``, waited for: the reply.
inline nlohmann::json join(seventhslide::machine::Machine& machine, const std::string& code)
{
    std::optional<nlohmann::json> reply;
    machine.join(code, [&](nlohmann::json r) { reply = std::move(r); });
    REQUIRE(seventhslide::test::wait_until([&] { return reply.has_value(); }, 20000));
    return *reply;
}

/// ``host`` joins ``church``'s library as an editor and is in step with it.
inline void edit_at(link_fixture::Computer& church, server_fixture::ServerHost& host, const crypto::SigningKey& admin)
{
    REQUIRE(host.join(church.members().invite(sync::Role::Editor, link_fixture::k_expires, admin, {},
                                              sync::ComputerAddress{church.me.machine, church.key(), {}}))
                ["ok"]
            == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(server_fixture::settle_all({&church}, host));
}

/// The machine's row in ``db``'s library, if it has one.
inline std::optional<seventhslide::model::SignageMachine> row_of(seventhslide::db::Database& db, const std::string& machine)
{
    return seventhslide::db::SignageRepository(db).machine(machine);
}

/// A library online on "church", kept by a server that edits it, and a
/// signage machine joined to it through the server: each hears the other on
/// the network, and the server has found the machine.
struct OnNetwork {
    link_fixture::Computer church{"church", "Church PC"};
    server_fixture::ServerHost host;
    sync::MemberLog::Founded founded;
    seventhslide::test::TempDir dir;
    model::MachineHardware hardware = screens(1);
    std::unique_ptr<machine::Machine> machine;

    /// The machine plays with ``player``, when given, and updates as
    /// ``updates`` say; the server sends by itself after ``auto_send``.
    explicit OnNetwork(machine::Player* player = nullptr, machine::MachineUpdater::Options updates = {},
                       link::AutoSender::Waits auto_send = {.settle_ms = 500, .stand_in_ms = 500})
        : host(true, auto_send), founded(link_fixture::put_online(church))
    {
        edit_at(church, host, founded.admin);
        auto options = options_in(dir.path / "machine", &hardware);
        options.player = player;
        options.updates = std::move(updates);
        machine = std::make_unique<machine::Machine>(std::move(options));
        host->discovery()->set_targets({{QHostAddress::LocalHost, machine->node().discovery()->port()}});
        machine->node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});
        const auto reply =
            join(*machine, church.members().invite(sync::Role::Signage, link_fixture::k_expires, founded.admin));
        INFO(reply.dump());
        REQUIRE(reply.value("ok", false));
        REQUIRE(seventhslide::test::wait_until([&] { return host->node().found_machines(uid()).contains(id()); },
                                               30000));
        REQUIRE(server_fixture::settle_all({&church}, host));
    }

    [[nodiscard]] const std::string& uid() const { return church.uid; }
    /// The machine's id in the library.
    [[nodiscard]] std::string id() const { return machine->node().identity(uid()).machine; }
};

}  // namespace seventhslide::test::signage_machine
