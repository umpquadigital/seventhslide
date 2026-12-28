#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "fixture_files.hpp"
#include "signage_machine_test_helpers.hpp"
#include "signage_update_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "test_qml.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include "machine_controller.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/library/library.hpp>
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
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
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
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using nlohmann::json;
using seventhslide::link::PairingGuest;
using seventhslide::machine::Machine;
using seventhslide::machine::MachineController;
using seventhslide::machine::MachineOptions;
using seventhslide::model::MachineHardware;
using seventhslide::sync::Numbered;
using seventhslide::sync::Role;
using seventhslide::test::need;
using seventhslide::test::wait_until;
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
    edit_at(church, host, founded.admin);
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
    const auto code = church.members().invite(Role::Signage, k_expires, founded.admin);
    const auto reply = join(machine, code);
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
    REQUIRE(wait_until([&] { return row_of(library, id).has_value(); }, 30000));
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
    auto* lib = need(machine.node().library(church.uid));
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
        REQUIRE(wait_until([&] { return row_of(library, id)->hardware.displays.size() == 2; }, 20000));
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
    SECTION("renamed by an editor, it is called so on the list and to the editors, and when it starts again")
    {
        REQUIRE(host->node().rename_machine(church.uid, id, "Foyer screen").empty());
        REQUIRE(wait_until([&] { return row_of(library, id)->name == "Foyer screen"; }));
        REQUIRE(settle_all({&church}, host));
        REQUIRE(wait_until([&] {
            const auto now = church.list();
            return now.find(id) != nullptr && now.find(id)->name == "Foyer screen";
        }));
        CHECK(machine.identity().computer == "Foyer screen");
        CHECK(seventhslide::link::SyncSettings::load(dir.path / "machine").computer_name == "Foyer screen");
        // One of the library that is no machine of it is not renamed.
        CHECK_THAT(host->node().rename_machine(church.uid, "church", "Mine"), ContainsSubstring("not a signage machine"));
    }
    SECTION("left, it belongs to the library no more, and says it is still listed")
    {
        const auto left = machine.leave();
        CHECK(left.value("ok", false));
        CHECK(left.value("still_listed", false));
        CHECK_FALSE(machine.library().has_value());
        CHECK_FALSE(machine.leave().value("ok", true));
        CHECK(machine.node().library(church.uid) == nullptr);
        // Its invite let it in once.
        CHECK(join(machine, code).value("error", std::string())
              == "This computer joined by this invite before. Ask for a new one.");
        CHECK_FALSE(machine.library().has_value());
        CHECK_FALSE(std::filesystem::exists(dir.path / "machine" / "libraries" / church.uid));
    }
    SECTION("a computer connected only to the server hears its status through it")
    {
        std::size_t displays = 0;
        QObject::connect(&church.link, &seventhslide::link::Link::signage_status, &church.link,
                         [&](seventhslide::link::Peer*, const std::string& uid,
                             const seventhslide::link::SignageStatus& status, bool direct) {
                             if (uid == church.uid && status.machine == id && !direct) {
                                 displays = MachineHardware::from_json(status.status.at("hardware")).displays.size();
                             }
                         });
        hardware = screens(2);
        machine.refresh_hardware();
        REQUIRE(wait_until([&] { return displays == 2; }));
        CHECK(std::ranges::none_of(church.link.peers(),
                                   [&](const auto* peer) { return peer->machine_in(church.uid) == id; }));
    }
    SECTION("while it cannot save what comes, the computers that send to it are told")
    {
        const auto folder = seventhslide::library::sync_root(lib->root()) / "members" / "church";
        namespace fs = std::filesystem;
        const auto may_write = [&](bool may) {
            fs::permissions(folder, fs::perms::owner_write, may ? fs::perm_options::add : fs::perm_options::remove);
        };
        const auto restore = qScopeGuard([&] { may_write(true); });
        may_write(false);
        if (std::ofstream(folder / "probe").is_open()) {
            SKIP("Permissions do not stop this user from writing in a folder");
        }
        const auto said = [&] {
            const auto machines = host->node().found_machines(church.uid);
            return seventhslide::json::str_or(machines.at(id).status, "problem");
        };
        machine.node().link().shared().unanswered_ms = seventhslide::test::scaled(5000);  // tried again after it
        church.members().rename("Church office");
        church.changed();
        CHECK(wait_until([&] {
            return said() == "This machine couldn't save what the other computers sent. Make sure its disk isn't full. "
                             "It keeps trying.";
        }, seventhslide::test::scaled(30000)));
        may_write(true);
        CHECK(wait_until([&] { return said().empty(); }, seventhslide::test::scaled(30000)));
        CHECK(machine.problem().empty());
    }
    SECTION("an editor that reaches it over any network is told its status")
    {
        QSignalSpy told(&church.link, &seventhslide::link::Link::signage_status);
        church.link.connect_to("127.0.0.1", machine.port(), std::nullopt);
        REQUIRE(wait_until([&] {
            return std::ranges::any_of(church.link.peers(),
                                       [&](const auto* peer) { return peer->machine_in(church.uid) == id; });
        }));
        CHECK(wait_until([&] { return !told.isEmpty(); }, 20000));
    }
}

TEST_CASE("A computer on the machine's network pairs with it by the code it shows, and it joins by the invite sent",
          "[signage][machine][pairing]")
{
    Computer church{"church", "Church PC"};
    ServerHost host(true);
    const auto founded = put_online(church);
    edit_at(church, host, founded.admin);
    const seventhslide::test::TempDir dir;
    auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware));
    host->discovery()->set_targets({{QHostAddress::LocalHost, machine.node().discovery()->port()}});
    machine.node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});

    // Linked to no library, it says it waits to be paired: the server hears it.
    const auto fingerprint = machine.identity().key.public_key().fingerprint();
    const auto waits = [&] {
        return std::ranges::count(host->discovery()->pairable(), fingerprint,
                                  &seventhslide::link::Discovery::Pairable::fingerprint) > 0;
    };
    REQUIRE(wait_until(waits));
    const seventhslide::link::Discovery::Pairable here{fingerprint, QHostAddress::LocalHost, machine.port()};

    // The church asks its name, then has it show a code.
    PairingGuest guest(church.link, here);
    REQUIRE(wait_until([&] { return guest.name() == "Lobby screen"; }, 20000));
    guest.begin();
    REQUIRE(wait_until([&] { return guest.showing() && !machine.pairing().code().isEmpty(); }, 20000));
    const auto code = machine.pairing().code().toStdString();
    // Until the code is typed, the machine names the computer by its key.
    CHECK(machine.pairing().key()
          == QString::fromStdString(seventhslide::crypto::short_fingerprint(church.me.key.public_key().fingerprint())));
    CHECK(machine.pairing().with().isEmpty());
    CHECK_FALSE(machine.pairing().proven());

    // Another computer, meanwhile, is told to wait.
    {
        Computer hall{"hall", "Hall PC"};
        PairingGuest other(hall.link, here);
        QSignalSpy refused(&other, &PairingGuest::refused);
        REQUIRE(wait_until([&] { return !other.name().empty(); }, 20000));
        other.begin();
        REQUIRE(wait_until([&] { return !refused.isEmpty(); }, 20000));
        CHECK_THAT(refused.front().front().toString().toStdString(), ContainsSubstring("another code"));
        CHECK_FALSE(other.showing());
        CHECK(machine.pairing().code().toStdString() == code);
    }

    // The code typed, with a space: the machine reveals its nonce, which makes
    // that code, and names the computer now.
    REQUIRE(guest.prove(code.substr(0, 3) + " " + code.substr(3)));
    REQUIRE(wait_until([&] { return guest.proven(); }, 20000));
    CHECK(machine.pairing().proven());
    CHECK(machine.pairing().with() == QStringLiteral("Church PC"));

    // The invite sent: it joins.
    QSignalSpy ended(&guest, &PairingGuest::ended);
    guest.send_invite(church.members().invite(Role::Signage, k_expires, founded.admin));
    REQUIRE(wait_until([&] { return !ended.isEmpty(); }, 30000));
    CHECK(ended.front().front().toString().isEmpty());
    REQUIRE(machine.library().has_value());
    CHECK(machine.library()->uid == church.uid);
    CHECK(machine.pairing().code().isEmpty());

    // Linked, it waits no more, and lets no pairing in.
    REQUIRE(wait_until([&] { return !waits(); }));
    PairingGuest late(church.link, here);
    QSignalSpy late_ended(&late, &PairingGuest::ended);
    REQUIRE(wait_until([&] { return !late_ended.isEmpty(); }, 20000));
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
        REQUIRE(wait_until([this] { return ready; }));
    }

    /// Send ``m``: the first answer to it.
    json ask(const json& m)
    {
        got.clear();
        REQUIRE(peer);
        peer->send_pairing(m);
        REQUIRE(wait_until([this] { return !got.empty(); }));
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

std::string other_than(const std::string& code)
{
    return code == "123456" ? "654321" : "123456";
}

}  // namespace

TEST_CASE("A computer sends its invite only to a machine that committed once, to the nonce that makes the code typed",
          "[signage][machine]")
{
    using seventhslide::signage::new_pairing_nonce;
    using seventhslide::signage::pairing_code;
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

    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware, /*discovery=*/false);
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
    PairingGuest guest(church.link, {machine.identity().key.public_key().fingerprint(),
                                     QHostAddress::LocalHost, machine.port()});
    QSignalSpy refused(&guest, &PairingGuest::refused);
    REQUIRE(wait_until([&] { return !guest.name().empty(); }));
    guest.begin();
    REQUIRE(wait_until([&] { return !refused.isEmpty(); }));
    CHECK_THAT(refused.front().front().toString().toStdString(), ContainsSubstring("8 min"));
}

TEST_CASE("A computer that has not typed the code gives way to another after a while, however often it asks again, "
          "and one that typed it does not",
          "[signage][machine]")
{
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
    Computer church{"church", "Church PC"};
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware, /*discovery=*/false));
    PairingGuest guest(church.link, {machine.identity().key.public_key().fingerprint(),
                                     QHostAddress::LocalHost, machine.port()});
    QSignalSpy refused(&guest, &PairingGuest::refused);
    REQUIRE(wait_until([&] { return !guest.name().empty(); }, 20000));
    guest.begin();
    REQUIRE(wait_until([&] { return guest.showing() && !machine.pairing().code().isEmpty(); }, 20000));
    guest.cancel();
    REQUIRE(wait_until([&] { return machine.pairing().code().isEmpty(); }, 20000));
    guest.begin();
    REQUIRE(wait_until([&] { return !refused.isEmpty(); }, 20000));
    CHECK_FALSE(guest.showing());
    CHECK(machine.pairing().code().isEmpty());
    // Asked again once it may be.
    REQUIRE(wait_until([&] {
        guest.begin();
        return guest.showing();
    }));
}

TEST_CASE("A signage machine does not start with a file of its own it cannot read", "[signage][machine]")
{
    using seventhslide::test::write_file_bytes;
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    const auto data = dir.path / "machine";
    std::filesystem::create_directories(data);
    const auto refused = [&](const std::string& name, const std::string& text, const std::string& why) {
        CAPTURE(name, text);
        write_file_bytes(data / name, text);
        CHECK_THROWS_WITH(Machine(options_in(data, &hardware, /*discovery=*/false)),
                          ContainsSubstring(name) && ContainsSubstring(why));
        CHECK(seventhslide::util::read_file(data / name) == text);
        std::filesystem::remove(data / name);
    };
    refused("held.json", "{", "is damaged");
    refused("held.json", "{}", "is damaged");
    refused("held.json", R"({"format": 2, "library": {"uid": "x"}})", "is damaged");
    refused("held.json", R"({"format": 3, "library": null})", "is version 3");
    refused("machine.json", "{", "is damaged");
    refused("sync_settings.json", "{", "is damaged");
}

TEST_CASE("A signage machine whose library's folder cannot be read says so, and syncs it once it can",
          "[signage][machine]")
{
    OnNetwork net;
    const auto data = net.dir.path / "machine";
    const auto members = data / "libraries" / net.uid() / "sync" / "members";
    net.machine.reset();
    // A file in its place: what cannot be looked into, whoever runs this.
    std::filesystem::rename(members, data / "members");
    seventhslide::test::write_file_bytes(members, "");
    auto options = options_in(data, &net.hardware, /*discovery=*/false);
    options.hold_again_ms = 100;
    Machine machine(std::move(options));
    REQUIRE(machine.library());
    CHECK(machine.node().library(net.uid()) == nullptr);
    CHECK_THAT(machine.problem(), ContainsSubstring("cannot all be read"));

    std::filesystem::remove(members);
    std::filesystem::rename(data / "members", members);
    CHECK(wait_until([&] { return machine.node().library(net.uid()) != nullptr; }, 10000));
    CHECK(machine.problem().empty());
}

TEST_CASE("A signage machine linked by an earlier version plays on, and says that it has to be linked again",
          "[signage][machine]")
{
    seventhslide::test::QtBootstrap qt;
    const seventhslide::test::TempDir dir;
    const auto data = dir.path / "machine";
    seventhslide::test::unpack_beta4("signage", data);
    const auto libraries = seventhslide::test::files_under(data / "libraries");
    const auto hardware = screens(1);
    Machine machine(options_in(data, &hardware, /*discovery=*/false));
    REQUIRE(machine.library());
    CHECK(machine.node().library(machine.library()->uid) == nullptr);
    REQUIRE(wait_until([&] { return machine.playing().has_value(); }));
    CHECK(machine.playing()->name == "Welcome loop");
    CHECK(machine.status().value("problem", std::string())
          == "This machine was linked by an earlier SeventhSlide. It keeps playing, but gets nothing new until it is "
             "linked again.");
    CHECK(seventhslide::test::files_under(data / "libraries") == libraries);
}

TEST_CASE("A signage machine answers its commands over its control socket", "[signage][machine]")
{
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = options_in(dir.path / "machine", &hardware, /*discovery=*/false);
    options.control = true;
    // A lock a machine that died left behind, naming a process that runs
    // (this one), keeps nothing out.
    std::filesystem::create_directories(dir.path / "machine");
    seventhslide::test::write_file_bytes(dir.path / "machine" / "signage.lock",
                                         std::to_string(QCoreApplication::applicationPid()) + "\nseventhslide\n");
    Machine machine(std::move(options));
    // Another with the same folder is refused.
    CHECK_THROWS_WITH(Machine(options_in(dir.path / "machine", &hardware, /*discovery=*/false)),
                      ContainsSubstring("Another signage machine"));
    const auto ask = [&](const char* command) {
        auto answer = std::async(std::launch::async, [&] {
            return seventhslide::machine::ask_machine(dir.path / "machine", {{"command", command}}, 10000);
        });
        REQUIRE(wait_until([&] { return answer.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }));
        return answer.get();
    };
    const auto status = ask("status");
    CHECK(status.value("name", std::string()) == "Lobby screen");
    CHECK(status.value("app", std::string()) == seventhslide::version_string());
    CHECK(status.at("library").is_null());
    CHECK_THROWS_AS(seventhslide::machine::ask_machine(dir.path / "nobody", {{"command", "status"}}, 2000),
                    seventhslide::link::NobodyListening);
    // Asked to quit, it says which process to wait for, then ends.
    QSignalSpy quit(&machine, &Machine::quit_asked);
    const auto quitting = ask("quit");
    CHECK(quitting.value("ok", false));
    CHECK(quitting.value("pid", qint64{0}) == QCoreApplication::applicationPid());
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
    CHECK_THROWS_AS(read_signage_command_line({"leave", "--name", "Hall"}), std::invalid_argument);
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

/// A machine's window (SignageWindow.qml) over ``controller``; what it warns
/// of is kept.
struct MachineWindow {
    QStringList warnings;
    seventhslide::test::QmlScene scene;
    QQuickWindow* window = nullptr;

    explicit MachineWindow(MachineController& controller)
    {
        QObject::connect(&scene.engine(), &QQmlEngine::warnings, [this](const QList<QQmlError>& errors) {
            for (const auto& e : errors) {
                warnings << e.toString();
            }
        });
        window = need(qobject_cast<QQuickWindow*>(
            scene.create_from_module("SeventhSlide.Signage", "SignageWindow",
                                     {{QStringLiteral("machine"), QVariant::fromValue(&controller)}})));
    }

    [[nodiscard]] QQuickItem* item(const char* name) const
    {
        return window->findChild<QQuickItem*>(QString::fromLatin1(name));
    }
    [[nodiscard]] QString text(const char* name) const
    {
        return need(item(name))->property("text").toString();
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

TEST_CASE("A signage machine in no library says on its screen how it is added, with its name and where it is",
          "[signage][machine][ui]")
{
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    auto options = at_address(dir.path / "machine", &hardware, "192.168.1.40");
    options.discovery = false;
    Machine machine(std::move(options));
    MachineController controller(machine);
    CHECK(controller.hosts() == QStringList{QStringLiteral("192.168.1.40")});
    MachineWindow shown(controller);
    // The project's logo, how it is added, and under that the machine.
    REQUIRE(shown.item("logo") != nullptr);
    REQUIRE(wait_until([&] { return shown.item("logo")->property("status").toInt() == 1; }));  // Image.Ready
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("Sync settings"));
    CHECK(shown.text("machineLine") == QStringLiteral("Lobby screen @ 192.168.1.40"));
    CHECK_FALSE(shown.item("pairingCode")->isVisible());

    // Names, its own and other computers', are shown as they are, not read as
    // markup.
    CHECK(shown.item("machineLine")->property("textFormat").toInt() == Qt::PlainText);
    CHECK(shown.item("headline")->property("textFormat").toInt() == Qt::PlainText);
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine joins no computer that has not typed its code, and its screen names one by its key "
          "until it has",
          "[signage][machine][ui]")
{
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware, /*discovery=*/false));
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
    CHECK_FALSE(machine.library().has_value());
    CHECK_FALSE(shown.item("pairingCode")->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("Sync settings"));
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine linked by an earlier version shows a code when asked, over nothing it plays",
          "[signage][machine][ui]")
{
    const seventhslide::test::TempDir dir;
    seventhslide::test::unpack_beta4("signage", dir.path / "machine");
    // Or going off as it joined another, what it plays noted as that one's.
    if (GENERATE(false, true)) {
        const auto active = dir.path / "machine" / "active.json";
        auto was = json::parse(seventhslide::util::read_file(active).value_or(std::string()));
        was["library"] = std::string(32, 'a');
        seventhslide::test::write_file_bytes(active, was.dump());
    }
    const auto hardware = screens(1);
    Machine machine(options_in(dir.path / "machine", &hardware, /*discovery=*/false));
    MachineController controller(machine);
    MachineWindow shown(controller);
    REQUIRE(wait_until([&] { return controller.playing(); }));
    CHECK_FALSE(need(shown.item("headline"))->isVisible());
    RawPairing raw("raw", "Main PC", machine.port());
    REQUIRE(raw.begin().value("type", std::string()) == "pair_shown");
    CHECK(shown.item("pairingCode")->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring(raw.key()));
    REQUIRE(raw.ask({{"type", "pair_invite"}, {"invite", "an invite"}}).value("type", std::string()) == "pair_done");
    CHECK_FALSE(shown.item("headline")->isVisible());
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine in a library that plays nothing says so on its screen, and shows nothing of its own "
          "while it plays",
          "[signage][machine][ui]")
{
    OnNetwork net;
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    auto* screen = need(shown.item("headline"));
    CHECK(screen->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("No program is playing"));
    CHECK_FALSE(shown.item("pairingCode")->isVisible());
    CHECK(shown.text("machineLine").startsWith(QStringLiteral("Lobby screen")));
    send_by_hand(net, net.host->node(), make_program(net, "Lobby"));
    CHECK_FALSE(screen->isVisible());
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine removed from its library stops playing, and its screen says how it is added again",
          "[signage][machine][ui]")
{
    OnNetwork net;
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    send_by_hand(net, net.host->node(), make_program(net, "Lobby"));
    REQUIRE_FALSE(shown.item("headline")->isVisible());

    net.church.members().remove(net.id(), net.founded.admin);
    net.church.sync();
    REQUIRE(wait_until([&] { return !net.machine->library().has_value(); }));
    CHECK_FALSE(net.machine->playing().has_value());
    CHECK(shown.item("headline")->isVisible());
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("Sync settings"));

    // Added again, it stays.
    const auto reply = join(*net.machine, net.church.members().invite(Role::Signage, k_expires, net.founded.admin));
    INFO(reply.dump());
    CHECK(reply.value("ok", false));
    REQUIRE(settle_all({&net.church}, net.host));
    CHECK(net.machine->library().has_value());
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

TEST_CASE("A signage machine the other computers leave out, or whose own list lost an entry, says so",
          "[signage][machine]")
{
    OnNetwork net;
    const auto data = net.dir.path / "machine";
    const auto id = net.id();
    const bool own = GENERATE(false, true);
    CAPTURE(own);
    net.machine.reset();
    net.host.stop();
    seventhslide::sync::FolderStore at_machine(data / "libraries" / net.uid() / "sync");
    auto& loses = own ? static_cast<seventhslide::sync::SyncStore&>(at_machine) : net.church.store;
    for (const auto& name : loses.entries()) {
        if ((name.machine == id && !own) || (name.machine == net.church.me.machine && name.sequence == 1)) {
            loses.set_aside_entry(name);
        }
    }
    net.church.changed();
    auto options = options_in(data, &net.hardware, /*discovery=*/false);
    options.reach_options.left_out_ms = 1000;
    Machine machine(std::move(options));
    if (own) {
        CHECK_THAT(machine.problem(), ContainsSubstring("list of computers is missing on this machine"));
        // It knows no computer without the founding: they reach it.
        net.church.link.connect_to("127.0.0.1", machine.port(), std::nullopt);
    } else {
        CHECK(machine.problem().empty());
        machine.node().reach().set_typed_addresses(net.church.key().fingerprint(),
                                                   {"127.0.0.1:" + std::to_string(net.church.port())});
        REQUIRE(wait_until([&] { return !machine.problem().empty(); }, 60000));
        CHECK_THAT(machine.problem(), ContainsSubstring("don't share the library with this machine"));
        CHECK(machine.status()["problem"] == machine.problem());
        seventhslide::test::copy_member_entries(at_machine, net.church.store);
        net.church.changed();
        machine.node().reach().try_again_now();
    }
    // It has what it lost from the church, or the church has.
    INFO(machine.problem());
    CHECK(wait_until([&] { return machine.problem().empty(); }, 60000));
    CHECK(machine.library().has_value());
}

TEST_CASE("A signage machine whose list has it removed as it starts leaves its library", "[signage][machine]")
{
    OnNetwork net;
    const auto data = net.dir.path / "machine";
    const auto id = net.id();
    net.machine.reset();
    net.church.members().remove(id, net.founded.admin);
    std::filesystem::copy(net.church.root.path / "sync" / "members",
                          data / "libraries" / net.uid() / "sync" / "members",
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing);
    // Reached by nobody: what it has itself says so.
    Machine machine(options_in(data, &net.hardware, /*discovery=*/false));
    CHECK(wait_until([&] { return !machine.library().has_value(); }));
}

TEST_CASE("A signage machine says on its screen that it is updating", "[signage][machine][ui][update]")
{
    OlderMachine older;
    older.releases.publish(OlderMachine::k_newer);
    OnNetwork net(nullptr, older.options());
    MachineController controller(*net.machine);
    MachineWindow shown(controller);
    REQUIRE(wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    const auto version = QString::fromLatin1(OlderMachine::k_newer);
    CHECK(shown.text("headline") == QStringLiteral("Updating to SeventhSlide %1…").arg(version));
    CHECK(shown.item("headline")->isVisible());
    // It was not: as before.
    older.installer.done("The disk is full.");
    CHECK_THAT(shown.text("headline").toStdString(), ContainsSubstring("No program is playing"));
    INFO(shown.warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(shown.warnings.isEmpty());
}

// Run by hand:
//     SEVENTHSLIDE_SHOTS_DIR=out ./seventhslide_tests_ui "[.signageshots]"
TEST_CASE("Signage machine shots", "[.signageshots]")
{
    const char* out = std::getenv("SEVENTHSLIDE_SHOTS_DIR");
    REQUIRE(out != nullptr);
    std::filesystem::create_directories(out);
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
    edit_at(church, host, founded.admin);
    const seventhslide::test::TempDir dir;
    const auto hardware = screens(1);
    Machine machine(at_address(dir.path / "machine", &hardware, "192.168.1.40"));
    host->discovery()->set_targets({{QHostAddress::LocalHost, machine.node().discovery()->port()}});
    machine.node().discovery()->set_targets({{QHostAddress::LocalHost, host->discovery()->port()}});
    MachineController controller(machine);
    MachineWindow shown(controller);
    shown.window->setVisibility(QWindow::Windowed);
    shown.window->resize(1280, 720);
    REQUIRE(wait_until([&] { return shown.item("logo")->property("status").toInt() == 1; }));  // Image.Ready
    shoot(shown.window, "signage_machine_waiting");

    const seventhslide::link::Discovery::Pairable here{machine.identity().key.public_key().fingerprint(),
                                                       QHostAddress::LocalHost, machine.port()};
    PairingGuest guest(church.link, here);
    REQUIRE(wait_until([&] { return !guest.name().empty(); }, 20000));
    guest.begin();
    REQUIRE(wait_until([&] { return !controller.pairingCode().isEmpty(); }, 20000));
    shoot(shown.window, "signage_machine_pairing");

    REQUIRE(guest.prove(controller.pairingCode().toStdString()));
    REQUIRE(wait_until([&] { return guest.proven(); }, 20000));
    QSignalSpy ended(&guest, &PairingGuest::ended);
    guest.send_invite(church.members().invite(Role::Signage, k_expires, founded.admin));
    REQUIRE(wait_until([&] { return !ended.isEmpty(); }, 30000));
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
    REQUIRE(wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    shoot(second.window, "signage_machine_updating");
    const QStringList warnings = shown.warnings + second.warnings;
    INFO(warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(warnings.isEmpty());
}

TEST_CASE("The program runs as a signage machine, and ends cleanly when the system or its quit command asks",
          "[signage][machine]")
{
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

    // SIGTERM (a service stopping it): it ends as it does when it is asked
    // to quit, rather than being cut off.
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
}

#ifndef Q_OS_WIN
TEST_CASE("Signals end the program however many come at once, and its sockets for them are its own",
          "[signage][platform]")
{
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
