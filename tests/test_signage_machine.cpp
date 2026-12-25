// A signage machine (``seventhslide --signage``) as the program runs it: it
// joins a library over real connections, keeps nothing of it but the member
// list, tells the editors on its network what it has, and its screens and
// commands do what they say. Its screens' shots are taken by hand
// ("[.signageshots]").

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "signage_machine_test_helpers.hpp"
#include "signage_update_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include "icon_image_provider.hpp"
#include "machine_controller.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/link/pairing.hpp>
#include <seventhslide/link/sync_settings.hpp>
#include <seventhslide/machine/machine.hpp>
#include <seventhslide/machine/run.hpp>
#include <seventhslide/platform/quit_on_signals.hpp>
#include <seventhslide/signage/pairing.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/version.hpp>

#include <seventhslide/util/read_file.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <QTimer>
#ifdef Q_OS_WIN
// MSG whole: a connection to a signal with JSON in it asks whether QDebug
// writes that, which weighs QCoreApplication's operator<< for a MSG.
#include <qt_windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using nlohmann::json;
using seventhslide::machine::Machine;
using seventhslide::machine::MachineController;
using seventhslide::machine::MachineOptions;
using seventhslide::model::MachineHardware;
using seventhslide::sync::Numbered;
using seventhslide::sync::Role;
using namespace seventhslide::test::link_fixture;
using namespace seventhslide::test::server_fixture;
using namespace seventhslide::test::signage_machine;
using namespace seventhslide::test::signage_update;


TEST_CASE("A signage machine joins over real peers, and an editor connected to it records what it has",
          "[signage][machine]")
{
    Computer church{"church", "Church PC"};
    ServerHost host(true);
    const auto founded = put_online(church);
    // The server, an editor here, keeps the library; the church reaches it.
    REQUIRE(host.join(church.members().invite(Role::Editor, k_expires, founded.admin, {},
                                              seventhslide::sync::ComputerAddress{church.me.machine, church.key(), {}}))
                ["ok"]
            == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    const auto server_machine = host->node().identity(church.uid).machine;
    REQUIRE(church.list().find(server_machine) != nullptr);
    CHECK(church.list().find(server_machine)->role == Role::Editor);

    const seventhslide::test::TempDir dir;
    auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware));
    // Each hears the other on the network.
    host->discovery()->set_targets({{QHostAddress::LocalHost, machine.node().discovery()->port()}});
    machine.node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});

    // An invite for a computer that holds the library is not one for it.
    CHECK_THAT(join(machine, church.members().invite(Role::Viewer, k_expires, founded.admin))
                   .value("error", std::string()),
               ContainsSubstring("Invite a Signage Machine"));
    // Joined through the server, which the invite names.
    const auto reply = join(machine, church.members().invite(Role::Signage, k_expires, founded.admin));
    INFO(reply.dump());
    REQUIRE(reply.value("ok", false));
    CHECK(reply.value("library", std::string()) == church.uid);
    REQUIRE(machine.library().has_value());
    CHECK(machine.library()->uid == church.uid);
    // Linked to one library at a time: an invite for another is refused until
    // it leaves this one.
    {
        Computer hall{"hall", "Hall PC"};
        const auto hall_founded = put_online(hall);
        CHECK_THAT(join(machine, hall.members().invite(Role::Signage, k_expires, hall_founded.admin))
                       .value("error", std::string()),
                   ContainsSubstring("Leave it first"));
        CHECK(machine.library()->uid == church.uid);
        CHECK(machine.node().library(hall.uid) == nullptr);
    }

    // The server hears it, finds it on its network, and writes what it has.
    auto library = host.database(church.uid);
    const auto id = machine.node().identity(church.uid).machine;
    REQUIRE(seventhslide::test::wait_until([&] { return row_of(library, id).has_value(); }, 30000));
    const auto row = *row_of(library, id);
    CHECK(row.name == "Lobby screen");
    CHECK(row.hardware == hardware);
    const auto found = host->node().found_machines(church.uid);
    REQUIRE(found.contains(id));
    CHECK(found.at(id).status.value("app", std::string()) == seventhslide::version_string());
    CHECK(found.at(id).status.value("playing", json(1)).is_null());

    // On the list as a signage machine, with every entry of it, and nothing
    // else of the library: no change file, snapshot, log entry or media.
    REQUIRE(settle_all({&church}, host));
    auto* lib = machine.node().library(church.uid);
    REQUIRE(lib != nullptr);
    const auto list = seventhslide::sync::read_members(lib->store(), church.uid);
    REQUIRE(list.find(id) != nullptr);
    CHECK(list.find(id)->role == Role::Signage);
    CHECK(list.find("church") != nullptr);
    CHECK(list.find(server_machine) != nullptr);
    CHECK(lib->store().machines(Numbered::Changes).empty());
    CHECK(lib->store().machines(Numbered::Log).empty());
    CHECK(lib->store().snapshots().empty());
    CHECK(lib->store().admin_keys().empty());
    CHECK_FALSE(std::filesystem::exists(lib->media()));

    SECTION("a status with new hardware is written once, and the row syncs")
    {
        const auto own_files = [&] { return host.server->library(church.uid)->store().sequences(Numbered::Changes, server_machine).size(); };
        // Its status said again, the same: nothing written.
        const auto before = own_files();
        QSignalSpy changed(&machine, &Machine::changed);
        machine.node().signage_status_changed();
        seventhslide::test::run_events_for(1500);
        // Its hardware looked at again, the same: nothing said.
        machine.refresh_hardware();
        CHECK(changed.isEmpty());
        REQUIRE(settle_all({&church}, host));
        CHECK(own_files() == before);
        // A screen plugged in: written, once.
        hardware = screens(2);
        machine.refresh_hardware();
        REQUIRE(seventhslide::test::wait_until([&] { return row_of(library, id)->hardware.displays.size() == 2; },
                                               20000));
        REQUIRE(settle_all({&church}, host));
        CHECK(own_files() == before + 1);
        // And the church has the row.
        church.sync();
        REQUIRE(settle_all({&church}, host));
        church.sync();
        const auto at_church = row_of(church.db, id);
        REQUIRE(at_church.has_value());
        CHECK(at_church->hardware.displays.size() == 2);
    }
    SECTION("renamed, it is called so on the list and to the editors")
    {
        CHECK(machine.rename("  ").size() > 0);
        REQUIRE(machine.rename("Foyer screen").empty());
        REQUIRE(seventhslide::test::wait_until([&] { return row_of(library, id)->name == "Foyer screen"; }, 20000));
        REQUIRE(settle_all({&church}, host));
        REQUIRE(seventhslide::test::wait_until(
            [&] {
                const auto now = church.list();
                return now.find(id) != nullptr && now.find(id)->name == "Foyer screen";
            },
            20000));
    }
    SECTION("left, it belongs to the library no more, and says it is still listed")
    {
        const auto left = machine.leave();
        CHECK(left.value("ok", false));
        CHECK(left.value("still_listed", false));
        CHECK_FALSE(machine.library().has_value());
        CHECK_FALSE(machine.leave().value("ok", true));
        CHECK(machine.node().library(church.uid) == nullptr);
    }
    SECTION("a computer connected only to the server hears its status through it")
    {
        std::vector<std::string> through;
        QObject::connect(&church.link, &seventhslide::link::Link::signage_status, &church.link,
                         [&](seventhslide::link::Peer*, const std::string& uid,
                             const seventhslide::link::SignageStatus& status, bool direct) {
                             if (uid == church.uid && status.machine == id && !direct) {
                                 through.push_back(status.status.value("name", std::string()));
                             }
                         });
        CHECK(machine.rename("Porch screen").empty());
        REQUIRE(seventhslide::test::wait_until(
            [&] { return std::ranges::find(through, "Porch screen") != through.end(); }, 20000));
        CHECK(std::ranges::none_of(church.link.peers(),
                                   [&](const auto* peer) { return peer->machine_in(church.uid) == id; }));
    }
    SECTION("an editor that reaches it over any network is told its status")
    {
        QSignalSpy told(&church.link, &seventhslide::link::Link::signage_status);
        church.link.connect_to("127.0.0.1", machine.port(), std::nullopt);
        REQUIRE(seventhslide::test::wait_until(
            [&] {
                return std::ranges::any_of(church.link.peers(),
                                           [&](const auto* peer) { return peer->machine_in(church.uid) == id; });
            },
            20000));
        CHECK(seventhslide::test::wait_until([&] { return !told.isEmpty(); }, 20000));
    }
}

TEST_CASE("A computer on the machine's network pairs with it by the code it shows, and it joins by the invite sent",
          "[signage][machine][pairing]")
{
    Computer church{"church", "Church PC"};
    ServerHost host(true);
    const auto founded = put_online(church);
    REQUIRE(host.join(church.members().invite(Role::Editor, k_expires, founded.admin, {},
                                              seventhslide::sync::ComputerAddress{church.me.machine, church.key(), {}}))
                ["ok"]
            == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    const seventhslide::test::TempDir dir;
    auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware));
    host->discovery()->set_targets({{QHostAddress::LocalHost, machine.node().discovery()->port()}});
    machine.node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});

    // Linked to no library, it says it waits to be paired: the server hears it.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto waiting = host->discovery()->pairable();
            return std::ranges::any_of(waiting, [&](const auto& m) {
                return m.fingerprint == machine.identity().key.public_key().fingerprint();
            });
        },
        20000));
    const seventhslide::link::Discovery::Pairable here{machine.identity().key.public_key().fingerprint(),
                                                       QHostAddress::LocalHost, machine.port()};

    // The church asks its name, then has it show a code.
    seventhslide::link::PairingGuest guest(church.link, here);
    REQUIRE(seventhslide::test::wait_until([&] { return guest.name() == "Lobby screen"; }, 20000));
    guest.begin();
    REQUIRE(seventhslide::test::wait_until([&] { return guest.showing() && !machine.pairing().code().isEmpty(); },
                                           20000));
    const auto code = machine.pairing().code().toStdString();
    CHECK(code.size() == 6);
    // Until the code is typed, the machine names the computer by its key.
    CHECK(machine.pairing().key()
          == QString::fromStdString(seventhslide::crypto::short_fingerprint(church.me.key.public_key().fingerprint())));
    CHECK(machine.pairing().with().isEmpty());
    CHECK_FALSE(machine.pairing().proven());
    // Not a code: nothing is sent.
    CHECK_FALSE(guest.prove("12"));

    // Another computer, meanwhile, is told to wait.
    {
        Computer hall{"hall", "Hall PC"};
        seventhslide::link::PairingGuest other(hall.link, here);
        QSignalSpy refused(&other, &seventhslide::link::PairingGuest::refused);
        REQUIRE(seventhslide::test::wait_until([&] { return !other.name().empty(); }, 20000));
        other.begin();
        REQUIRE(seventhslide::test::wait_until([&] { return !refused.isEmpty(); }, 20000));
        CHECK_THAT(refused.front().front().toString().toStdString(), ContainsSubstring("another code"));
        CHECK_FALSE(other.showing());
        CHECK(machine.pairing().code().toStdString() == code);
    }

    // The code typed, with a space: the machine reveals its nonce, which makes
    // that code, and names the computer now.
    REQUIRE(guest.prove(code.substr(0, 3) + " " + code.substr(3)));
    REQUIRE(seventhslide::test::wait_until([&] { return guest.proven(); }, 20000));
    CHECK(machine.pairing().proven());
    CHECK(machine.pairing().with() == QStringLiteral("Church PC"));

    // The invite sent: it joins.
    QSignalSpy ended(&guest, &seventhslide::link::PairingGuest::ended);
    guest.send_invite(church.members().invite(Role::Signage, k_expires, founded.admin));
    REQUIRE(seventhslide::test::wait_until([&] { return !ended.isEmpty(); }, 30000));
    CHECK(ended.front().front().toString().isEmpty());
    REQUIRE(machine.library().has_value());
    CHECK(machine.library()->uid == church.uid);
    CHECK(machine.pairing().code().isEmpty());

    // Linked, it waits no more, and lets no pairing in.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto waiting = host->discovery()->pairable();
            return std::ranges::none_of(waiting, [&](const auto& m) {
                return m.fingerprint == machine.identity().key.public_key().fingerprint();
            });
        },
        20000));
    seventhslide::link::PairingGuest late(church.link, here);
    QSignalSpy late_ended(&late, &seventhslide::link::PairingGuest::ended);
    REQUIRE(seventhslide::test::wait_until([&] { return !late_ended.isEmpty(); }, 20000));
    CHECK(late.name().empty());
}

namespace {

/// A computer that pairs as no SeventhSlide does: it sends the pairing
/// messages it is told to over a pairing connection, and keeps what comes.
struct RawPairing {
    Computer computer;
    QPointer<seventhslide::link::Peer> peer;
    bool ready = false;
    std::vector<json> got;

    RawPairing(const std::string& machine, const std::string& name, quint16 port) : computer{machine, name}
    {
        QObject::connect(&computer.link, &seventhslide::link::Link::pairing_ready, &computer.link,
                         [this](seventhslide::link::Peer* p) { ready = ready || p == peer.data(); });
        QObject::connect(&computer.link, &seventhslide::link::Link::pairing_message, &computer.link,
                         [this](seventhslide::link::Peer* p, const json& m) {
                             if (p == peer.data()) {
                                 got.push_back(m);
                             }
                         });
        peer = computer.link.connect_to_pair(QStringLiteral("127.0.0.1"), port);
        REQUIRE(seventhslide::test::wait_until([this] { return ready; }));
    }

    /// Send ``m``: the first answer to it.
    json ask(const json& m)
    {
        got.clear();
        REQUIRE(peer);
        peer->send_pairing(m);
        REQUIRE(seventhslide::test::wait_until([this] { return !got.empty(); }));
        return got.front();
    }
    json begin() { return ask({{"type", "pair_begin"}, {"nonce", seventhslide::signage::new_pairing_nonce()}}); }
    /// Whether ``type`` came since the last ``ask``.
    [[nodiscard]] bool heard(const std::string& type) const
    {
        return std::ranges::any_of(got, [&](const json& m) { return m.value("type", std::string()) == type; });
    }
    [[nodiscard]] std::string key() const
    {
        return seventhslide::crypto::short_fingerprint(computer.me.key.public_key().fingerprint());
    }
};

/// A code that is not ``code``.
std::string other_than(const std::string& code)
{
    return code == "123456" ? "654321" : "123456";
}

}  // namespace

TEST_CASE("A computer sends its invite only to a machine that committed once, to the nonce that makes the code typed",
          "[signage][machine]")
{
    using seventhslide::link::PairingGuest;
    using seventhslide::signage::new_pairing_nonce;
    using seventhslide::signage::pairing_code;
    using seventhslide::test::wait_until;
    seventhslide::test::ensure_qt_application();
    Computer church{"church", "Church PC"};
    // A machine with a script of its own.
    Computer hostile{"hostile", "Lobby screen"};
    hostile.link.shared().pairs = [] { return true; };
    std::string theirs;
    std::string typed;
    int invites = 0;
    seventhslide::link::Peer* over = nullptr;
    QObject::connect(&hostile.link, &seventhslide::link::Link::pairing_message, &hostile.link,
                     [&](seventhslide::link::Peer* peer, const json& m) {
                         const auto type = m.value("type", std::string());
                         if (type == "pair_hello") {
                             peer->send_pairing({{"type", "pair_name"}, {"name", "Lobby\nscreen"}});
                         } else if (type == "pair_begin") {
                             over = peer;
                             theirs = m.value("nonce", std::string());
                         } else if (type == "pair_code") {
                             typed = m.value("code", std::string());
                         } else if (type == "pair_invite") {
                             ++invites;
                         }
                     });
    const seventhslide::link::Discovery::Pairable machine{hostile.me.key.public_key().fingerprint(),
                                                          QHostAddress::LocalHost, hostile.link.port()};
    const auto code_of = [&](const std::string& mine) {
        return pairing_code(church.me.key.public_key().fingerprint(), hostile.me.key.public_key().fingerprint(), theirs,
                            mine);
    };
    const auto shown = [&](const std::string& to, const std::string& mine) {
        over->send_pairing(
            {{"type", "pair_shown"}, {"nonce", to}, {"commit", seventhslide::signage::pairing_commitment(mine)}});
    };
    const auto proven = [&](const std::string& mine) {
        over->send_pairing({{"type", "pair_proven"}, {"nonce", mine}});
    };
    // ``guest``'s code shown, committed to ``mine``; then ``code`` typed.
    const auto typing = [&](PairingGuest& guest, const std::string& mine, const auto& code) {
        theirs.clear();
        typed.clear();
        REQUIRE(wait_until([&] { return !guest.name().empty(); }));
        guest.begin();
        REQUIRE(wait_until([&] { return !theirs.empty(); }));
        shown(theirs, mine);
        REQUIRE(wait_until([&] { return guest.showing(); }));
        REQUIRE(guest.prove(code(mine)));
        REQUIRE(wait_until([&] { return !typed.empty(); }));
    };

    // A second commitment for one code: it ends, nothing typed.
    {
        PairingGuest guest(church.link, machine);
        QSignalSpy ended(&guest, &PairingGuest::ended);
        // Its name is printed as one line.
        REQUIRE(wait_until([&] { return !guest.name().empty(); }));
        CHECK(guest.name().find('\n') == std::string::npos);
        guest.begin();
        REQUIRE(wait_until([&] { return !theirs.empty(); }));
        // One for another nonce is none; the first for this one is taken.
        const auto mine = new_pairing_nonce();
        shown(std::string(64, '0'), mine);
        shown(theirs, mine);
        REQUIRE(wait_until([&] { return guest.showing(); }));
        CHECK(ended.isEmpty());
        shown(theirs, new_pairing_nonce());
        REQUIRE(wait_until([&] { return !ended.isEmpty(); }));
        CHECK_FALSE(guest.showing());
        CHECK_FALSE(ended.front().front().toString().isEmpty());
        CHECK(typed.empty());
    }
    // The nonce revealed, the one committed to, makes another code.
    {
        PairingGuest guest(church.link, machine);
        QSignalSpy ended(&guest, &PairingGuest::ended);
        const auto mine = new_pairing_nonce();
        typing(guest, mine, [&](const std::string& m) { return other_than(code_of(m)); });
        proven(mine);
        REQUIRE(wait_until([&] { return !ended.isEmpty(); }));
        CHECK_FALSE(ended.front().front().toString().isEmpty());
        CHECK_FALSE(guest.proven());
        guest.send_invite("an invite");
    }
    // The nonce revealed makes the code typed, but is not the one committed to.
    {
        PairingGuest guest(church.link, machine);
        QSignalSpy ended(&guest, &PairingGuest::ended);
        const auto other = new_pairing_nonce();
        typing(guest, new_pairing_nonce(), [&](const std::string&) { return code_of(other); });
        proven(other);
        REQUIRE(wait_until([&] { return !ended.isEmpty(); }));
        CHECK_FALSE(ended.front().front().toString().isEmpty());
        CHECK_FALSE(guest.proven());
        guest.send_invite("an invite");
    }
    // Both hold: the invite goes.
    {
        PairingGuest guest(church.link, machine);
        const auto mine = new_pairing_nonce();
        typing(guest, mine, code_of);
        CHECK(typed == code_of(mine));
        proven(mine);
        REQUIRE(wait_until([&] { return guest.proven(); }));
        guest.send_invite("an invite");
        REQUIRE(wait_until([&] { return invites == 1; }));
    }
}

TEST_CASE("A signage machine shows a new code only twice as long after a wrong one, and takes no code meanwhile",
          "[signage][machine]")
{
    using seventhslide::link::PairingHost;
    STATIC_REQUIRE(PairingHost::wait_after(3000, 0) == 3000);
    STATIC_REQUIRE(PairingHost::wait_after(3000, 1) == 6000);
    STATIC_REQUIRE(PairingHost::wait_after(3000, 2) == 12000);
    STATIC_REQUIRE(PairingHost::wait_after(3000, 1000) == PairingHost::k_most_between_ms);
    STATIC_REQUIRE(PairingHost::wait_after(0, 5) == 0);

    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware);
    options.discovery = false;
    constexpr int k_between_s = 4 * 60;
    options.pairing.between_ms = k_between_s * 1000;
    Machine machine(std::move(options));
    RawPairing raw("raw", "Main PC", machine.port());

    REQUIRE(raw.begin().value("type", std::string()) == "pair_shown");
    const auto code = machine.pairing().code().toStdString();
    const auto wrong = raw.ask({{"type", "pair_code"}, {"code", other_than(code)}});
    CHECK(wrong.value("type", std::string()) == "pair_done");
    CHECK_FALSE(wrong.value("ok", true));
    CHECK(machine.pairing().code().isEmpty());

    // A second try at once: no new code, for twice the time, and no code is
    // taken.
    const auto busy = raw.begin();
    CHECK(busy.value("type", std::string()) == "pair_busy");
    const int wait_s = busy.value("wait_s", 0);
    CHECK(wait_s > k_between_s);
    CHECK(wait_s <= 2 * k_between_s);
    const auto again = raw.ask({{"type", "pair_code"}, {"code", code}});
    CHECK(again.value("type", std::string()) == "pair_done");
    CHECK_FALSE(again.value("ok", true));
    CHECK(machine.pairing().code().isEmpty());
    CHECK_FALSE(machine.library().has_value());

    // A computer that pairs as one does is told how long.
    Computer church{"church", "Church PC"};
    seventhslide::link::PairingGuest guest(church.link, {machine.identity().key.public_key().fingerprint(),
                                                         QHostAddress::LocalHost, machine.port()});
    QSignalSpy refused(&guest, &seventhslide::link::PairingGuest::refused);
    REQUIRE(seventhslide::test::wait_until([&] { return !guest.name().empty(); }));
    guest.begin();
    REQUIRE(seventhslide::test::wait_until([&] { return !refused.isEmpty(); }));
    CHECK_THAT(refused.front().front().toString().toStdString(), ContainsSubstring("8 min"));
}

TEST_CASE("A computer that has not typed the code gives way to another after a while, however often it asks again, "
          "and one that typed it does not",
          "[signage][machine]")
{
    using seventhslide::link::PairingGuest;
    using seventhslide::test::wait_until;
    seventhslide::test::ensure_qt_application();
    Computer screen{"screen", "Lobby screen"};
    screen.link.shared().pairs = [] { return true; };
    std::vector<std::string> invites;
    constexpr int k_held_ms = 300;
    constexpr qint64 k_between_ms = 50;
    seventhslide::link::PairingHost host(
        screen.link, [] { return std::string("Lobby screen"); }, [] { return true; },
        [&](const std::string& invite, const std::function<void(std::string)>& done) {
            invites.push_back(invite);
            done({});
        },
        {k_held_ms, k_between_ms});
    RawPairing a("a", "Main PC", screen.link.port());
    REQUIRE(a.begin().value("type", std::string()) == "pair_shown");
    CHECK(host.key() == QString::fromStdString(a.key()));
    // Asking again, now and then shown a new code, it holds the machine no
    // longer for it.
    QElapsedTimer since;
    since.start();
    while (since.elapsed() < k_held_ms) {
        const auto type = a.begin().value("type", std::string());
        REQUIRE((type == "pair_shown" || type == "pair_busy"));
    }

    Computer hall{"hall", "Hall PC"};
    PairingGuest b(hall.link, {screen.me.key.public_key().fingerprint(), QHostAddress::LocalHost, screen.link.port()});
    REQUIRE(wait_until([&] { return !b.name().empty(); }));
    b.begin();
    REQUIRE(wait_until([&] { return b.showing(); }));
    CHECK(host.key()
          == QString::fromStdString(seventhslide::crypto::short_fingerprint(hall.me.key.public_key().fingerprint())));
    REQUIRE(wait_until([&] { return a.heard("pair_cancel"); }));
    // A code from another computer, even the one shown, is not taken, and
    // ends nothing.
    const auto stray = a.ask({{"type", "pair_code"}, {"code", host.code().toStdString()}});
    CHECK(stray.value("type", std::string()) == "pair_done");
    CHECK_FALSE(stray.value("ok", true));
    CHECK_FALSE(host.code().isEmpty());
    CHECK(b.showing());

    // Typed: no other takes the machine from it, and it joins by its invite.
    REQUIRE(b.prove(host.code().toStdString()));
    REQUIRE(wait_until([&] { return b.proven(); }));
    CHECK(host.with() == QStringLiteral("Hall PC"));
    CHECK(a.begin().value("type", std::string()) == "pair_busy");
    QSignalSpy ended(&b, &PairingGuest::ended);
    b.send_invite("an invite");
    REQUIRE(wait_until([&] { return !ended.isEmpty(); }));
    CHECK(ended.front().front().toString().isEmpty());
    CHECK(invites == std::vector<std::string>{"an invite"});
    CHECK(host.code().isEmpty());
}

TEST_CASE("A machine shows a computer a new code only so often", "[signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    Computer church{"church", "Church PC"};
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware);
    options.discovery = false;
    Machine machine(std::move(options));
    seventhslide::link::PairingGuest guest(church.link, {machine.identity().key.public_key().fingerprint(),
                                                         QHostAddress::LocalHost, machine.port()});
    QSignalSpy refused(&guest, &seventhslide::link::PairingGuest::refused);
    REQUIRE(seventhslide::test::wait_until([&] { return !guest.name().empty(); }, 20000));
    guest.begin();
    REQUIRE(seventhslide::test::wait_until([&] { return guest.showing() && !machine.pairing().code().isEmpty(); },
                                           20000));
    guest.cancel();
    REQUIRE(seventhslide::test::wait_until([&] { return machine.pairing().code().isEmpty(); }, 20000));
    guest.begin();
    REQUIRE(seventhslide::test::wait_until([&] { return !refused.isEmpty(); }, 20000));
    CHECK_FALSE(guest.showing());
    CHECK(machine.pairing().code().isEmpty());
    // Asked again once it may be.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            guest.begin();
            return guest.showing();
        },
        20000));
}

TEST_CASE("A signage machine's PIN, kept salted and hashed, guards nothing until set", "[signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware);
    options.discovery = false;
    Machine machine(std::move(options));
    CHECK_FALSE(machine.has_pin());
    CHECK(machine.check_pin("anything"));
    CHECK_FALSE(machine.set_pin("12").empty());
    CHECK_FALSE(machine.set_pin("12ab").empty());
    REQUIRE(machine.set_pin("2468").empty());
    CHECK(machine.has_pin());
    CHECK(machine.check_pin("2468"));
    CHECK_FALSE(machine.check_pin("1357"));
    const auto kept = seventhslide::util::read_file(dir.path / "machine" / "pin.json");
    REQUIRE(kept.has_value());
    CHECK(kept->find("2468") == std::string::npos);

    MachineController controller(machine);
    CHECK_FALSE(controller.unlocked());
    CHECK_FALSE(controller.rename(QStringLiteral("Hall")).isEmpty());
    CHECK_FALSE(controller.unlock(QStringLiteral("1357")).isEmpty());
    CHECK(controller.unlock(QStringLiteral("2468")).isEmpty());
    CHECK(controller.rename(QStringLiteral("Hall")).isEmpty());
    CHECK(controller.name() == QStringLiteral("Hall"));
    controller.lock();
    CHECK_FALSE(controller.unlocked());

    // Tried too often, the next try waits, even with the PIN.
    for (int i = 0; i < MachineController::k_tries; ++i) {
        CHECK_FALSE(controller.unlock(QStringLiteral("0000")).isEmpty());
    }
    CHECK_THAT(controller.unlock(QStringLiteral("2468")).toStdString(), ContainsSubstring("Try again in"));
    CHECK_FALSE(controller.unlocked());
}

TEST_CASE("A signage machine does not start with a file of its own it cannot read, and opens for no PIN it cannot",
          "[signage][machine]")
{
    using seventhslide::test::write_file_bytes;
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    const auto data = dir.path / "machine";
    const auto options = [&] {
        auto out = options_in(data, &hardware);
        out.discovery = false;
        return out;
    };
    std::filesystem::create_directories(data);
    const auto refused = [&](const std::string& name, const std::string& text, const std::string& why) {
        CAPTURE(name, text);
        write_file_bytes(data / name, text);
        CHECK_THROWS_WITH(Machine(options()), ContainsSubstring(name) && ContainsSubstring(why));
        CHECK(seventhslide::util::read_file(data / name) == text);
        std::filesystem::remove(data / name);
    };
    refused("held.json", "{", "is damaged");
    refused("held.json", "{}", "is damaged");
    refused("held.json", R"({"format": 2, "library": {"uid": "x"}})", "is damaged");
    refused("held.json", R"({"format": 3, "library": null})", "is version 3");
    refused("machine.json", "{", "is damaged");
    refused("sync_settings.json", "{", "is damaged");

    write_file_bytes(data / "pin.json", "{");
    Machine machine(options());
    CHECK(machine.has_pin());
    CHECK_FALSE(machine.check_pin("2468"));
    CHECK_FALSE(machine.check_pin(""));
    CHECK_FALSE(machine.set_pin("2468").empty());
    CHECK(seventhslide::util::read_file(data / "pin.json") == "{");
}

TEST_CASE("A signage machine whose library's folder cannot be read says so, and syncs it once it can",
          "[signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto data = net.dir.path / "machine";
    const auto members = data / "libraries" / net.uid() / "sync" / "members";
    net.machine.reset();
    // A file in its place: what cannot be looked into, whoever runs this.
    std::filesystem::rename(members, data / "members");
    seventhslide::test::write_file_bytes(members, "");
    auto options = options_in(data, &net.hardware);
    options.discovery = false;
    options.hold_again_ms = 100;
    Machine machine(std::move(options));
    REQUIRE(machine.library());
    CHECK(machine.node().library(net.uid()) == nullptr);
    CHECK_THAT(machine.problem(), ContainsSubstring("cannot all be read"));

    std::filesystem::remove(members);
    std::filesystem::rename(data / "members", members);
    CHECK(seventhslide::test::wait_until([&] { return machine.node().library(net.uid()) != nullptr; }, 10000));
    CHECK(machine.problem().empty());
}

TEST_CASE("A signage machine answers its commands over its control socket", "[signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware, true);
    options.discovery = false;
    // A lock a machine that died left behind, naming a process that runs
    // (this one), keeps nothing out.
    std::filesystem::create_directories(dir.path / "machine");
    seventhslide::test::write_file_bytes(dir.path / "machine" / "signage.lock",
                                         std::to_string(QCoreApplication::applicationPid()) + "\nseventhslide\n");
    Machine machine(std::move(options));
    // Another with the same folder is refused.
    {
        auto again = options_in(dir.path / "machine", &hardware);
        again.discovery = false;
        CHECK_THROWS_WITH(Machine(std::move(again)), ContainsSubstring("Another signage machine"));
    }
    std::optional<json> status;
    std::thread asker([&] {
        status = seventhslide::machine::ask_machine(dir.path / "machine", {{"command", "status"}}, 10000);
    });
    REQUIRE(seventhslide::test::wait_until([&] { return status.has_value(); }, 10000));
    asker.join();
    CHECK(status->value("name", std::string()) == "Lobby screen");
    CHECK(status->value("app", std::string()) == seventhslide::version_string());
    CHECK(status->at("library").is_null());
    CHECK_THROWS_AS(seventhslide::machine::ask_machine(dir.path / "nobody", {{"command", "status"}}, 2000),
                    seventhslide::link::NobodyListening);
    // Asked to quit, it says which process to wait for, then ends.
    QSignalSpy quit(&machine, &Machine::quit_asked);
    std::optional<json> quitting;
    std::thread quitter([&] {
        quitting = seventhslide::machine::ask_machine(dir.path / "machine", {{"command", "quit"}}, 10000);
    });
    REQUIRE(seventhslide::test::wait_until([&] { return quitting.has_value(); }, 10000));
    quitter.join();
    CHECK(quitting->value("ok", false));
    CHECK(quitting->value("pid", qint64{0}) == QCoreApplication::applicationPid());
    CHECK(quit.size() == 1);

    // The command line.
    using seventhslide::machine::read_signage_command_line;
    CHECK(read_signage_command_line({}).command.empty());
    CHECK(read_signage_command_line({"join", "CODE", "--data", "/srv/sign"}).args == std::vector<std::string>{"CODE"});
    CHECK(read_signage_command_line({"--port", "9000"}).port == 9000);
    CHECK(read_signage_command_line({"leave"}).command == "leave");
    CHECK_THROWS_AS(read_signage_command_line({"leave", "abc"}), std::invalid_argument);
    // What it is started with is no command's.
    CHECK_THROWS_AS(read_signage_command_line({"status", "--port", "9000"}), std::invalid_argument);
    CHECK_THROWS_AS(read_signage_command_line({"leave", "abc", "--name", "Hall"}), std::invalid_argument);
    CHECK_THROWS_AS(read_signage_command_line({"join"}), std::invalid_argument);
    CHECK(read_signage_command_line({"quit"}).command == "quit");
    CHECK_THROWS_AS(read_signage_command_line({"quit", "now"}), std::invalid_argument);
    CHECK_THROWS_AS(read_signage_command_line({"dance"}), std::invalid_argument);
    CHECK(read_signage_command_line({"--port", "65535"}).port == 65535);
    for (const auto* port : {"65536", "99999", "-1", "80x", ""}) {
        CAPTURE(port);
        CHECK_THROWS_AS(read_signage_command_line({"--port", port}), std::invalid_argument);
    }
}

namespace {

/// A machine's window (SignageWindow.qml), as the program opens it, over
/// ``controller``; what it warns of is kept.
struct MachineWindow {
    QQmlApplicationEngine engine;
    QStringList warnings;
    QQuickWindow* window = nullptr;

    explicit MachineWindow(MachineController& controller)
    {
        engine.addImageProvider(QStringLiteral("ssicon"), new seventhslide::app::IconImageProvider());
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, [this](const QList<QQmlError>& errors) {
            for (const auto& e : errors) {
                warnings << e.toString();
            }
        });
        engine.setInitialProperties({{QStringLiteral("machine"), QVariant::fromValue(&controller)}});
        engine.loadFromModule("SeventhSlide.Signage", "SignageWindow");
        REQUIRE(engine.rootObjects().size() == 1);
        window = qobject_cast<QQuickWindow*>(engine.rootObjects().front());
        REQUIRE(window != nullptr);
    }

    [[nodiscard]] QQuickItem* item(const char* name) const
    {
        return window->findChild<QQuickItem*>(QString::fromLatin1(name));
    }
    [[nodiscard]] QString text(const char* name) const
    {
        auto* found = item(name);
        REQUIRE(found != nullptr);
        return found->property("text").toString();
    }
};

/// A machine that says it is at ``address`` on its network, in ``data``.
MachineOptions at_address(const std::filesystem::path& data, const MachineHardware* hardware, const char* address)
{
    std::filesystem::create_directories(data);
    seventhslide::link::SyncSettings settings;
    settings.addresses = {address};
    REQUIRE(settings.save(data));
    return options_in(data, hardware);
}

}  // namespace

TEST_CASE("A signage machine's screens: how it is added, with its name and where it is, then the status screen "
          "behind its PIN",
          "[signage][machine][ui]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = at_address(dir.path / "machine", &hardware, "192.168.1.40");
    options.discovery = false;
    Machine machine(std::move(options));
    MachineController controller(machine);
    CHECK(controller.hosts() == QStringList{QStringLiteral("192.168.1.40")});
    MachineWindow shown(controller);
    auto* window = shown.window;
    // The project's logo, how it is added, and under that the machine.
    REQUIRE(shown.item("logo") != nullptr);
    REQUIRE(seventhslide::test::wait_until(
        [&] { return shown.item("logo")->property("status").toInt() == 1; }, 5000));  // Image.Ready
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("Sync settings"));
    CHECK(shown.text("machineLine") == QStringLiteral("Lobby screen @ 192.168.1.40"));
    CHECK_FALSE(shown.item("pairingCode")->isVisible());
    // An invite is given it in a terminal, not here.
    CHECK(shown.item("inviteField") == nullptr);

    // The status screen, a window of its own over the whole screen, shown
    // anew each time it opens: Ctrl+Alt+S from the machine's window.
    auto* status = window->property("statusScreenWindow").value<QQuickWindow*>();
    REQUIRE(status != nullptr);
    CHECK_FALSE(status->isVisible());
    CHECK(status->flags().testFlag(Qt::WindowStaysOnTopHint));
    const auto on_status = [&](const char* name) {
        return status->findChild<QQuickItem*>(QString::fromLatin1(name));
    };
    QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
    QTest::qWait(20);
    REQUIRE(status->isVisible());
    CHECK(status->visibility() == QWindow::FullScreen);
    CHECK(status->screen() == window->screen());
    // Names, its own and other computers', are shown as they are, not read as
    // markup.
    CHECK(shown.item("machineLine")->property("textFormat").toInt() == Qt::PlainText);
    for (const char* name :
         {"machineName", "playingText", "problemText", "libraryName", "connectedText", "confirmText"}) {
        CAPTURE(name);
        REQUIRE(on_status(name) != nullptr);
        CHECK(on_status(name)->property("textFormat").toInt() == Qt::PlainText);
    }
    // A PIN set first, then its controls.
    REQUIRE(on_status("pinField") != nullptr);
    CHECK(on_status("pinField")->isVisible());
    CHECK(controller.setPin(QStringLiteral("1234")).isEmpty());
    QTest::qWait(20);
    CHECK(on_status("nameField")->isVisible());
    // Ctrl+Alt+S from its own window closes it, locking the controls.
    QTest::keyClick(status, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
    QTest::qWait(20);
    CHECK_FALSE(status->isVisible());
    CHECK_FALSE(controller.unlocked());
    // However it closes, they lock: here the system closing it.
    REQUIRE(QMetaObject::invokeMethod(window, "openStatus"));
    REQUIRE(status->isVisible());
    CHECK(controller.unlock(QStringLiteral("1234")).isEmpty());
    CHECK(controller.unlocked());
    status->close();
    QTest::qWait(20);
    CHECK_FALSE(status->isVisible());
    CHECK_FALSE(controller.unlocked());
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine's status screen is worked from the keyboard", "[signage][machine][ui][keyboard]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    auto* status = shown.window->property("statusScreenWindow").value<QQuickWindow*>();
    REQUIRE(status != nullptr);
    REQUIRE(QMetaObject::invokeMethod(shown.window, "openStatus"));
    status->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(status));
    const auto tab_to = [&](const char* name) {
        for (int i = 0; i < 12; ++i) {
            QTest::keyClick(status, Qt::Key_Tab);
            if (status->activeFocusItem() != nullptr
                && status->activeFocusItem()->objectName() == QLatin1String(name)) {
                return true;
            }
        }
        return false;
    };

    // The PIN is typed, and its button pressed.
    for (const char digit : {'1', '2', '3', '4'}) {
        QTest::keyClick(status, digit);
    }
    REQUIRE(tab_to("pinButton"));
    QTest::keyClick(status, Qt::Key_Space);
    CHECK(controller.unlocked());
    REQUIRE(tab_to("closeStatusButton"));
    QTest::keyClick(status, Qt::Key_Return);
    CHECK_FALSE(status->isVisible());
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine joins no computer that has not typed its code, and its screen names one by its key "
          "until it has",
          "[signage][machine][ui]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware);
    options.discovery = false;
    options.pairing.between_ms = 0;
    Machine machine(std::move(options));
    MachineController controller(machine);
    MachineWindow shown(controller);
    RawPairing raw("raw", "Main PC", machine.port());

    // Its code shown: the screen names the computer by its key, not by the
    // name it gives.
    REQUIRE(raw.begin().value("type", std::string()) == "pair_shown");
    CHECK(controller.pairingKey() == QString::fromStdString(raw.key()));
    CHECK(controller.pairingWith().isEmpty());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring(raw.key()));
    CHECK_THAT(shown.text("headline").toStdString(), !ContainsSubstring("Main PC"));
    CHECK(shown.item("pairingCode")->isVisible());

    // An invite, no code typed: refused, and the code is shown no more.
    const auto no_code = raw.ask({{"type", "pair_invite"}, {"invite", "an invite"}});
    CHECK(no_code.value("type", std::string()) == "pair_done");
    CHECK_FALSE(no_code.value("ok", true));
    CHECK(machine.pairing().code().isEmpty());

    // A wrong code: likewise.
    REQUIRE(raw.begin().value("type", std::string()) == "pair_shown");
    const auto wrong = raw.ask({{"type", "pair_code"}, {"code", other_than(machine.pairing().code().toStdString())}});
    CHECK(wrong.value("type", std::string()) == "pair_done");
    CHECK_FALSE(wrong.value("ok", true));
    CHECK(machine.pairing().code().isEmpty());
    CHECK_FALSE(machine.library().has_value());
    CHECK_FALSE(shown.item("pairingCode")->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("Sync settings"));
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine in a library that plays nothing says so on its screen, and shows nothing of its own "
          "while it plays",
          "[signage][machine][ui]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    auto* screen = shown.item("headline");
    REQUIRE(screen != nullptr);
    CHECK(screen->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("No program is playing"));
    CHECK_FALSE(shown.item("pairingCode")->isVisible());
    CHECK(shown.text("machineLine").startsWith(QStringLiteral("Lobby screen")));
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine says on its screens how its updates stand", "[signage][machine][ui][update]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    older.releases.publish(OlderMachine::k_newer);
    OnNetwork net(nullptr, older.options());
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    const auto version = QString::fromLatin1(OlderMachine::k_newer);
    CHECK(shown.text("headline") == QStringLiteral("Updating to SeventhSlide %1…").arg(version));
    CHECK(shown.item("headline")->isVisible());
    CHECK(shown.text("updateText").contains(QStringLiteral("Installing SeventhSlide %1.").arg(version)));
    // It was not: as before, and why.
    older.installer.done("The disk is full.");
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("No program is playing"));
    CHECK(shown.text("updateText").endsWith(QStringLiteral("was not installed: The disk is full.")));
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

// Run by hand, as the operator UI's are (ui_shots.cpp):
//     SEVENTHSLIDE_SHOTS_DIR=out ./seventhslide_tests_ui "[.signageshots]"
// The machine's own screen waiting to be added, showing the code while a
// computer pairs with it, in its library playing nothing, and updating.
TEST_CASE("Signage machine shots", "[.signageshots]")
{
    const char* out = std::getenv("SEVENTHSLIDE_SHOTS_DIR");
    REQUIRE(out != nullptr);
    std::filesystem::create_directories(out);
    seventhslide::test::ensure_qt_application();
    const auto shoot = [&](QQuickWindow* window, const char* name) {
        QTest::qWait(100);
        const auto path = std::filesystem::path(out) / (std::string(name) + ".png");
        REQUIRE(window->grabWindow().save(QString::fromStdString(path.string())));
    };

    // As a computer pairs with it: a library kept by a server the church
    // reaches.
    Computer church{"church", "Church PC"};
    ServerHost host(true);
    const auto founded = put_online(church);
    REQUIRE(host.join(church.members().invite(Role::Editor, k_expires, founded.admin, {},
                                              seventhslide::sync::ComputerAddress{church.me.machine, church.key(), {}}))
                ["ok"]
            == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    Machine machine(at_address(dir.path / "machine", &hardware, "192.168.1.40"));
    host->discovery()->set_targets({{QHostAddress::LocalHost, machine.node().discovery()->port()}});
    machine.node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});
    MachineController controller(machine);
    MachineWindow shown(controller);
    shown.window->setVisibility(QWindow::Windowed);
    shown.window->resize(1280, 720);
    REQUIRE(seventhslide::test::wait_until(
        [&] { return shown.item("logo")->property("status").toInt() == 1; }, 5000));  // Image.Ready
    shoot(shown.window, "signage_machine_waiting");

    const seventhslide::link::Discovery::Pairable here{machine.identity().key.public_key().fingerprint(),
                                                       QHostAddress::LocalHost, machine.port()};
    seventhslide::link::PairingGuest guest(church.link, here);
    REQUIRE(seventhslide::test::wait_until([&] { return !guest.name().empty(); }, 20000));
    guest.begin();
    REQUIRE(seventhslide::test::wait_until([&] { return !controller.pairingCode().isEmpty(); }, 20000));
    shoot(shown.window, "signage_machine_pairing");

    REQUIRE(guest.prove(controller.pairingCode().toStdString()));
    REQUIRE(seventhslide::test::wait_until([&] { return guest.proven(); }, 20000));
    QSignalSpy ended(&guest, &seventhslide::link::PairingGuest::ended);
    guest.send_invite(church.members().invite(Role::Signage, k_expires, founded.admin));
    REQUIRE(seventhslide::test::wait_until([&] { return !ended.isEmpty(); }, 30000));
    REQUIRE(controller.joined());
    shoot(shown.window, "signage_machine_idle");

    // As an update is installed.
    OlderMachine older;
    older.releases.publish(OlderMachine::k_newer);
    OnNetwork net(nullptr, older.options());
    MachineController updating(*net.machine);
    MachineWindow second(updating);
    second.window->setVisibility(QWindow::Windowed);
    second.window->resize(1280, 720);
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    shoot(second.window, "signage_machine_updating");
    const QStringList warnings = shown.warnings + second.warnings;
    INFO(warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(warnings.isEmpty());
}

TEST_CASE("The program runs as a signage machine, and ends cleanly when the system or its quit command asks",
          "[signage][machine]")
{
#ifndef SEVENTHSLIDE_APP_PROGRAM
    SKIP("The program is not built here");
#else
    seventhslide::test::TempDir dir;
    const auto data = dir.path / "machine";
    // Found by nobody on this network.
    std::filesystem::create_directories(data);
    seventhslide::link::SyncSettings settings;
    settings.discovery = false;
    REQUIRE(settings.save(data));
    const QString program = QStringLiteral(SEVENTHSLIDE_APP_PROGRAM);
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    const QStringList at{QStringLiteral("--data"), QString::fromStdString(data.string())};

    QProcess machine;
    machine.setProcessEnvironment(env);
    machine.start(program, QStringList{QStringLiteral("--signage"), QStringLiteral("--port"), QStringLiteral("0"),
                                       QStringLiteral("--name"), QStringLiteral("Process machine")}
                               + at);
    REQUIRE(machine.waitForStarted());
    // Running once it answers its commands: what its status says.
    std::string said;
    const auto answers = [&] {
        QElapsedTimer started;
        started.start();
        while (started.elapsed() < 20000 && machine.state() == QProcess::Running) {
            QProcess status;
            status.setProcessEnvironment(env);
            status.start(program, QStringList{QStringLiteral("--signage"), QStringLiteral("status")} + at);
            if (status.waitForFinished(10000) && status.exitCode() == 0) {
                said = status.readAllStandardOutput().toStdString();
                return true;
            }
            QThread::msleep(100);
        }
        return false;
    };
    REQUIRE(answers());
    INFO(machine.readAllStandardError().toStdString());
    CHECK_THAT(said, ContainsSubstring("Process machine"));

    // SIGTERM (a service stopping it): it ends as it does when it restarts,
    // rather than being cut off.
    machine.terminate();
    REQUIRE(machine.waitForFinished(20000));
    CHECK(machine.exitStatus() == QProcess::NormalExit);
    CHECK(machine.exitCode() == 0);

    // Started again, and its quit command: it returns once the machine has
    // ended.
    machine.start(program, QStringList{QStringLiteral("--signage")} + at);
    REQUIRE(machine.waitForStarted());
    REQUIRE(answers());
    QProcess quit;
    quit.setProcessEnvironment(env);
    quit.start(program, QStringList{QStringLiteral("--signage"), QStringLiteral("quit")} + at);
    // Reaped here as it ends: the quit command waits for it to be gone.
    QElapsedTimer quitting;
    quitting.start();
    while (quit.state() != QProcess::NotRunning && quitting.elapsed() < 30000) {
        machine.waitForFinished(20);
        quit.waitForFinished(20);
    }
    REQUIRE(quit.state() == QProcess::NotRunning);
    CHECK(quit.exitCode() == 0);
    CHECK_THAT(quit.readAllStandardOutput().toStdString(), ContainsSubstring("ended"));
    // The machine is gone by then, but this QProcess learns so only when it
    // next looks, which may come after the quit command's last look: on
    // Windows it can still say Running. Gone already, it finishes at once.
    REQUIRE((machine.state() == QProcess::NotRunning || machine.waitForFinished(5000)));
    CHECK(machine.exitStatus() == QProcess::NormalExit);
    CHECK(machine.exitCode() == 0);
#endif
}

#ifndef Q_OS_WIN
TEST_CASE("Signals end the program however many come at once, and its sockets for them are its own",
          "[signage][platform]")
{
    seventhslide::test::ensure_qt_application();
    const auto sockets = [] {
        std::vector<int> out;
        for (int fd = 0; fd < 1024; ++fd) {
            struct stat info {};
            if (::fstat(fd, &info) == 0 && S_ISSOCK(info.st_mode)) {
                out.push_back(fd);
            }
        }
        return out;
    };
    constexpr int k_signals[] = {SIGTERM, SIGINT, SIGHUP};
    struct sigaction before[std::size(k_signals)] {};
    for (std::size_t i = 0; i < std::size(k_signals); ++i) {
        REQUIRE(::sigaction(k_signals[i], nullptr, &before[i]) == 0);
    }
    const auto had = sockets();
    seventhslide::platform::quit_on_signals();

    // A program this one starts gets neither end.
    int made = 0;
    for (const int fd : sockets()) {
        if (std::ranges::find(had, fd) == had.end()) {
            ++made;
            CHECK((::fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0);
        }
    }
    CHECK(made == 2);

    // More than the sockets hold, none read yet.
    errno = EDOM;
    for (int i = 0; i < 10000; ++i) {
        ::raise(SIGTERM);
    }
    const int left = errno;
    CHECK(left == EDOM);
    QTimer lost;
    lost.callOnTimeout([] { QCoreApplication::exit(1); });
    lost.start(20000);
    CHECK(QCoreApplication::exec() == 0);

    for (std::size_t i = 0; i < std::size(k_signals); ++i) {
        CHECK(::sigaction(k_signals[i], &before[i], nullptr) == 0);
    }
}
#endif
