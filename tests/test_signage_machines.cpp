// Settings › Signage's machines (SignageMachinesController): those found on
// this network and those known to the library only, each one's destinations
// (MachineDestinations, the destinations table's editor), set against what it
// last said it has, and what sending a program to it asks: the output that
// drives each destination, and the machine's own device for each live source
// that wants one.

#include "session_facade_fixture.hpp"

#include "machine_destinations.hpp"
#include "programs_controller.hpp"
#include "signage_machines_controller.hpp"
#include "test_wait.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/signage/send.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/update/update_settings.hpp>
#include <seventhslide/version.hpp>

#include <nlohmann/json.hpp>

#include <QSignalSpy>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide::test::facade;
using seventhslide::app::MachineDestinations;
using seventhslide::app::SignageMachinesController;
using seventhslide::db::SignageRepository;
using seventhslide::model::MachineHardware;
using seventhslide::sync::Role;

namespace {

/// Member ``machine`` of ``list``, called ``name``, in ``role``.
void add_member(seventhslide::sync::Members& list, const std::string& machine, const std::string& name, Role role)
{
    seventhslide::sync::Member m;
    m.machine = machine;
    m.key = seventhslide::crypto::SigningKey::generate().public_key();
    m.name = name;
    m.role = role;
    list.members.emplace(machine, std::move(m));
}

/// The machine listed as ``machine``; empty when it is not.
QVariantMap listed(const SignageMachinesController& machines, const QString& machine)
{
    for (const auto& m : machines.all()) {
        if (m.toMap().value(QStringLiteral("machine")).toString() == machine) {
            return m.toMap();
        }
    }
    return {};
}

/// Machine ``machine``'s destinations, as the table lists them.
QVariantList table_of(SignageMachinesController& machines, const QString& machine)
{
    machines.destinationEditor()->setMachine(machine);
    return machines.destinationEditor()->list(machine);
}

/// Give ``machine`` a destination of ``type``: its id, or empty when refused.
QString add_to(SignageMachinesController& machines, const QString& machine, const QString& type)
{
    machines.destinationEditor()->setMachine(machine);
    return machines.destinationEditor()->add(machine, type).value(QStringLiteral("id")).toString();
}

/// The ids of ``list``'s maps, in order.
QStringList ids_of(const QVariantList& list)
{
    QStringList out;
    for (const auto& v : list) {
        out << v.toMap().value(QStringLiteral("id")).toString();
    }
    return out;
}

}  // namespace

TEST_CASE("The Signage page lists the machines found on this network, and those known to the library only",
          "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    const auto uid = seventhslide::db::library_uid(*facade.open_library().database());

    // Without sync: the rows the library has.
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine hall;
    hall.machine_id = "hall";
    hall.name = "Hall screen";
    hall.hardware.displays = {{"serial:H1", "Hall TV", 1920, 1080}};
    hall.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(hall));
    machines.refresh();
    REQUIRE(machines.all().size() == 1);
    CHECK(listed(machines, QStringLiteral("hall")).value(QStringLiteral("found")) == false);
    CHECK(listed(machines, QStringLiteral("hall")).value(QStringLiteral("reportedAt")) == QStringLiteral("2026-11-30T09:00:00Z"));

    // With sync: the list's signage members, a machine that joined but never
    // said what it has among them; and the one found on this network, saying
    // what it has now.
    seventhslide::sync::Members list;
    list.library = uid;
    add_member(list, "church", "Church PC", Role::Editor);
    add_member(list, "hall", "Hall screen", Role::Signage);
    add_member(list, "lobby", "Lobby screen", Role::Signage);
    add_member(list, "porch", "Porch screen", Role::Signage);
    nlohmann::json status = {{"name", "Lobby screen"}, {"app", "9.9.9"}};
    status["cannot"] = nlohmann::json::array({"web"});
    status["hardware"]["displays"] = nlohmann::json::array({{{"key", "serial:L1"}, {"label", "Lobby TV"}}});
    std::map<std::string, SignageMachinesController::Heard> found{{"lobby", {status, true, {}, {}}}};
    facade.signageMachines()->set_network(
        {[&](const std::string& id) { return id == uid ? std::optional(list) : std::nullopt; },
         [&](const std::string& id) {
             return id == uid ? found : std::map<std::string, SignageMachinesController::Heard>{};
         }});

    REQUIRE(machines.all().size() == 3);
    const auto lobby = listed(machines, QStringLiteral("lobby"));
    CHECK(lobby.value(QStringLiteral("found")) == true);
    CHECK(lobby.value(QStringLiteral("onList")) == true);
    CHECK(lobby.value(QStringLiteral("app")) == QStringLiteral("9.9.9"));
    CHECK(lobby.value(QStringLiteral("cannot")).toStringList() == QStringList{QStringLiteral("web")});
    const auto displays = lobby.value(QStringLiteral("hardware")).toMap().value(QStringLiteral("displays")).toList();
    REQUIRE(displays.size() == 1);
    CHECK(displays.front().toMap().value(QStringLiteral("label")) == QStringLiteral("Lobby TV"));
    // Known only: by its row, and by the list alone.
    CHECK(listed(machines, QStringLiteral("hall")).value(QStringLiteral("found")) == false);
    CHECK(listed(machines, QStringLiteral("hall")).value(QStringLiteral("hardware")).toMap()
              .value(QStringLiteral("displays")).toList().size() == 1);
    CHECK(listed(machines, QStringLiteral("porch")).value(QStringLiteral("found")) == false);
    CHECK(listed(machines, QStringLiteral("porch")).value(QStringLiteral("reportedAt")).toString().isEmpty());
    // An editor is no machine.
    CHECK(listed(machines, QStringLiteral("church")).isEmpty());
    // In order by name.
    CHECK(machines.all().front().toMap().value(QStringLiteral("name")) == QStringLiteral("Hall screen"));

    // Lost from the network: known only.
    found.clear();
    machines.refresh();
    CHECK(listed(machines, QStringLiteral("lobby")).value(QStringLiteral("found")) == false);

    // Removed from the list: gone, with what was set for it.
    const auto program = facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    const auto hall_screen = add_to(machines, QStringLiteral("hall"), QStringLiteral("display"));
    REQUIRE_FALSE(hall_screen.isEmpty());
    repo.set_routes(program, "hall", {{hall_screen.toStdString(), repo.load_outputs(program).front().id}});
    list.members.at("hall").removed = true;
    machines.refresh();
    CHECK(listed(machines, QStringLiteral("hall")).isEmpty());
    CHECK_FALSE(repo.machine("hall").has_value());
    CHECK(repo.load_machine_destinations("hall").empty());
    CHECK(repo.load_routes(program, "hall").empty());

    // On a library this computer only views, it is listed and nothing more:
    // a machine removed is left for an editor to forget.
    REQUIRE(repo.record_machine(hall));
    facade.set_read_only(true);
    machines.refresh();
    CHECK_FALSE(machines.editable());
    CHECK(repo.machine("hall").has_value());
    CHECK(add_to(machines, QStringLiteral("hall"), QStringLiteral("display")).isEmpty());
    facade.signageMachines()->set_network({});
}

TEST_CASE("A machine's destinations are set up once, against what it last said it has", "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Lobby TV", 1920, 1080}};
    lobby.hardware.sound = {{"hdmi-0", "HDMI"}};
    lobby.hardware.decklink = {{"deck-0", "DeckLink Mini"}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");

    auto& editor = *machines.destinationEditor();
    editor.setMachine(machine);
    QSignalSpy changed(&editor, &MachineDestinations::changed);
    const auto row = [&](const QString& id) {
        for (const auto& v : editor.list(machine)) {
            if (v.toMap().value(QStringLiteral("id")) == id) {
                return v.toMap();
            }
        }
        return QVariantMap{};
    };

    // What it can have: screens, NDI sources and streams, and a sound device
    // and a DeckLink device as it has them; never a window or a virtual
    // camera, nor Live.
    QStringList kinds;
    for (const auto& v : editor.types()) {
        if (v.toMap().value(QStringLiteral("available")).toBool()) {
            kinds << v.toMap().value(QStringLiteral("type")).toString();
        }
    }
    CHECK(kinds
          == QStringList{QStringLiteral("display"), QStringLiteral("audio"), QStringLiteral("ndi"),
                         QStringLiteral("srt"), QStringLiteral("bmd")});
    CHECK(editor.add(machine, QStringLiteral("vcam")).contains(QStringLiteral("error")));
    CHECK_FALSE(editor.local());

    // Each on a screen or device of its own that it has, on; an NDI source by
    // a name of its own.
    const auto screen = editor.add(machine, QStringLiteral("display")).value(QStringLiteral("id")).toString();
    const auto deck = editor.add(machine, QStringLiteral("bmd")).value(QStringLiteral("id")).toString();
    const auto ndi = editor.add(machine, QStringLiteral("ndi")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(screen.isEmpty());
    REQUIRE_FALSE(deck.isEmpty());
    REQUIRE_FALSE(ndi.isEmpty());
    CHECK(changed.size() >= 3);
    CHECK(row(screen).value(QStringLiteral("screenKey")) == QStringLiteral("serial:L1"));
    CHECK(row(screen).value(QStringLiteral("screenLabel")) == QStringLiteral("Lobby TV"));
    CHECK(row(screen).value(QStringLiteral("enabled")).toBool());
    CHECK_FALSE(row(screen).value(QStringLiteral("missing")).toBool());
    CHECK(row(deck).value(QStringLiteral("targetKey")) == QStringLiteral("deck-0"));
    CHECK(row(ndi).value(QStringLiteral("type")) == QStringLiteral("ndi"));
    CHECK(editor.setNdiName(ndi, QStringLiteral("Lobby Out")).isEmpty());
    CHECK(row(ndi).value(QStringLiteral("targetKey")) == QStringLiteral("Lobby Out"));
    // Titled as an output's are, in the order they were put in.
    CHECK(ids_of(editor.list(machine)) == QStringList{screen, deck, ndi});
    CHECK(row(screen).value(QStringLiteral("name")).toString().startsWith(QStringLiteral("Display")));

    // Kept in the shape the output host reads, a row each, in their order.
    const auto records = repo.load_machine_destinations("lobby");
    REQUIRE(records.size() == 3);
    CHECK(records.at(0).value("key", std::string()) == "serial:L1");
    CHECK(records.at(0).value("enabled", false));
    CHECK(records.at(2).value("key", std::string()) == "Lobby Out");
    CHECK_FALSE(records.at(0).contains("output"));
    CHECK(facade.open_library().database()->query_int("SELECT COUNT(*) FROM signage_destinations", -1) == 3);
    CHECK(editor.move(ndi, -1).isEmpty());
    CHECK(ids_of(editor.list(machine)) == QStringList{screen, ndi, deck});
    CHECK(repo.load_machine_destinations("lobby").at(1).value("id", std::string()) == ndi.toStdString());

    // What it has not: no other screen, device or sound output, no NDI name
    // twice, no Live, no camera, no stream, no mode but the device's own, no
    // window on a desktop.
    CHECK_FALSE(editor.setScreen(screen, QStringLiteral("serial:X")).isEmpty());
    CHECK_FALSE(editor.setBmdDevice(deck, QStringLiteral("deck-9")).isEmpty());
    CHECK_FALSE(editor.setBmdMode(deck, QStringLiteral("1080p50")).isEmpty());
    CHECK_FALSE(editor.setIgnoreLive(screen, true).isEmpty());
    CHECK_FALSE(editor.setCamera(screen, QStringLiteral("/dev/video9")).isEmpty());
    CHECK_FALSE(editor.setStream(screen, {}).isEmpty());
    CHECK_FALSE(editor.setKeepAspect(screen, true).isEmpty());
    const auto other = editor.add(machine, QStringLiteral("ndi")).value(QStringLiteral("id")).toString();
    CHECK_FALSE(editor.setNdiName(other, QStringLiteral("lobby out")).isEmpty());
    CHECK(editor.remove(other).isEmpty());

    // One destination on a screen at a time: a second there is off, and
    // switched on, takes it.
    const auto second = editor.add(machine, QStringLiteral("display")).value(QStringLiteral("id")).toString();
    CHECK(row(second).value(QStringLiteral("screenKey")) == QStringLiteral("serial:L1"));
    CHECK_FALSE(row(second).value(QStringLiteral("enabled")).toBool());
    CHECK(editor.setEnabled(second, true).isEmpty());
    CHECK_FALSE(row(screen).value(QStringLiteral("enabled")).toBool());
    CHECK(editor.remove(second).isEmpty());

    // Its sound on a sound output the machine has; its format.
    CHECK_FALSE(editor.setAudioDevice(screen, QStringLiteral("spdif")).isEmpty());
    CHECK(editor.setAudioDevice(screen, QStringLiteral("hdmi-0")).isEmpty());
    CHECK(row(screen).value(QStringLiteral("audioDevice")) == QStringLiteral("hdmi-0"));
    CHECK(editor.soundDevices(screen).size() == 2);
    CHECK(editor.setFormat(ndi, 720, false).isEmpty());
    CHECK(row(ndi).value(QStringLiteral("maxHeight")) == 720);
    CHECK_FALSE(row(ndi).value(QStringLiteral("video")).toBool());
    CHECK(repo.load_machine_destinations("lobby").at(1).value("max_height", 0) == 720);

    CHECK(editor.setFrameRate(ndi, 25).isEmpty());
    CHECK(row(ndi).value(QStringLiteral("frameRate")) == 25);
    CHECK(repo.load_machine_destinations("lobby").at(1).value("frame_rate", 0) == 25);
    CHECK(editor.setFrameRate(ndi, 29.97).isEmpty());
    CHECK(row(ndi).value(QStringLiteral("frameRate")) == 29.97);
    CHECK(repo.load_machine_destinations("lobby").at(1).value("frame_rate", 0.0) == 29.97);
    CHECK_FALSE(editor.setFrameRate(ndi, 121).isEmpty());
    CHECK_FALSE(editor.setFrameRate(deck, 25).isEmpty());

    // A screen it no longer says it has is not connected.
    lobby.hardware.displays = {{"serial:L9", "Other TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T10:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    CHECK(row(screen).value(QStringLiteral("missing")).toBool());

    CHECK(editor.remove(screen).isEmpty());
    CHECK(editor.list(machine).size() == 2);
    // Another machine's are its own.
    CHECK(table_of(machines, QStringLiteral("hall")).isEmpty());
    CHECK(editor.list(machine).isEmpty());

    // On a library this computer only views, nothing changes.
    editor.setMachine(machine);
    facade.set_read_only(true);
    CHECK_FALSE(editor.setName(ndi, QStringLiteral("Out")).isEmpty());
    CHECK(editor.add(machine, QStringLiteral("ndi")).contains(QStringLiteral("error")));
}

TEST_CASE("A machine's destination keeps the part it shows through an edit", "[app][signage][destinations]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Lobby TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");
    auto& editor = *machines.destinationEditor();
    editor.setMachine(machine);
    const auto ndi = editor.add(machine, QStringLiteral("ndi")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(ndi.isEmpty());

    // One quarter of a wall, as a record sent with it says.
    auto record = repo.load_machine_destinations("lobby").at(0);
    const nlohmann::json region = {{"left", 0.5}, {"top", 0.5}, {"right", 1.0}, {"bottom", 1.0}};
    record["region"] = region;
    repo.save_machine_destination("lobby", record);

    // Another of its settings changed here keeps it.
    CHECK(editor.setFormat(ndi, 720, true).isEmpty());
    const auto kept = repo.load_machine_destinations("lobby").at(0);
    CHECK(kept.value("max_height", 0) == 720);
    CHECK(kept.value("region", nlohmann::json()) == region);
}

TEST_CASE("A machine's destinations table is told of each edit once", "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Lobby TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    const auto machine = QStringLiteral("lobby");
    auto& editor = *machines.destinationEditor();
    editor.setMachine(machine);
    machines.refresh();
    QSignalSpy changed(&editor, &MachineDestinations::changed);

    // Reading the library again after an edit tells nothing more.
    const auto id = editor.add(machine, QStringLiteral("display")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    CHECK(changed.size() == 1);
    machines.refresh();
    CHECK(changed.size() == 1);
    CHECK(editor.setName(id, QStringLiteral("Foyer")).isEmpty());
    machines.refresh();
    CHECK(changed.size() == 2);
    CHECK(editor.remove(id).isEmpty());
    machines.refresh();
    CHECK(changed.size() == 3);

    // What the machine says it has, changed, is told.
    lobby.hardware.displays = {{"serial:L9", "Other TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T10:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    CHECK(changed.size() == 4);
}

TEST_CASE("A machine's sound devices play on its sound outputs, one destination's sound on each",
          "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Lobby TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");
    auto& editor = *machines.destinationEditor();
    editor.setMachine(machine);
    const auto row = [&](const QString& id) {
        for (const auto& v : editor.list(machine)) {
            if (v.toMap().value(QStringLiteral("id")) == id) {
                return v.toMap();
            }
        }
        return QVariantMap{};
    };
    const auto type_row = [&](const char* type) {
        for (const auto& v : editor.types()) {
            if (v.toMap().value(QStringLiteral("type")).toString() == QLatin1String(type)) {
                return v.toMap();
            }
        }
        return QVariantMap{};
    };

    // No sound output said: none to add, and why.
    CHECK_FALSE(type_row("audio").value(QStringLiteral("available")).toBool());
    CHECK_FALSE(type_row("audio").value(QStringLiteral("unavailable")).toString().isEmpty());
    CHECK(editor.add(machine, QStringLiteral("audio")).contains(QStringLiteral("error")));

    lobby.hardware.sound = {{"hdmi-0", "HDMI"}, {"usb-0", "USB interface"}};
    lobby.reported_at = "2026-11-30T10:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    CHECK(type_row("audio").value(QStringLiteral("available")).toBool());

    // A screen's sound on one; a sound device goes on the other, and on.
    const auto screen = editor.add(machine, QStringLiteral("display")).value(QStringLiteral("id")).toString();
    REQUIRE(editor.setAudioDevice(screen, QStringLiteral("hdmi-0")).isEmpty());
    const auto desk = editor.add(machine, QStringLiteral("audio")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(desk.isEmpty());
    CHECK(row(desk).value(QStringLiteral("targetKey")) == QStringLiteral("usb-0"));
    CHECK(row(desk).value(QStringLiteral("screenLabel")) == QStringLiteral("USB interface"));
    CHECK(row(desk).value(QStringLiteral("enabled")).toBool());
    CHECK_FALSE(row(desk).value(QStringLiteral("missing")).toBool());
    CHECK_FALSE(row(desk).value(QStringLiteral("video")).toBool());
    // Its devices are the machine's, with no None: it is its device.
    CHECK(editor.soundDevices(desk).size() == 2);
    CHECK(editor.soundDevices(screen).size() == 3);
    CHECK_FALSE(editor.setSoundDevice(desk, QStringLiteral("spdif")).isEmpty());
    CHECK_FALSE(editor.setSoundDevice(screen, QStringLiteral("usb-0")).isEmpty());

    // Its layout, kept with it; one a screen's sound has too.
    CHECK(editor.setSoundLayout(desk, {{QStringLiteral("first"), 2}, {QStringLiteral("delayMs"), 80}}).isEmpty());
    const auto layout = row(desk).value(QStringLiteral("sound")).toMap();
    CHECK(layout.value(QStringLiteral("first")) == 2);
    CHECK(layout.value(QStringLiteral("channels")) == 2);
    CHECK(layout.value(QStringLiteral("delayMs")) == 80);
    CHECK(editor.setSoundLayout(screen, {{QStringLiteral("mono"), true}}).isEmpty());
    CHECK(row(screen).value(QStringLiteral("sound")).toMap().value(QStringLiteral("mono")).toBool());
    CHECK_FALSE(editor.setSoundLayout(desk, {{QStringLiteral("delayMs"), QStringLiteral("soon")}}).isEmpty());
    const auto records = repo.load_machine_destinations("lobby");
    REQUIRE(records.size() == 2);
    CHECK(records.at(1).value("sound", nlohmann::json::object()).value("delay_ms", 0) == 80);

    // One destination's sound on a device: the sound device moved to the
    // screen's takes it from the screen, and the screen's back takes it
    // from the sound device.
    CHECK(editor.setSoundDevice(desk, QStringLiteral("hdmi-0")).isEmpty());
    CHECK(row(screen).value(QStringLiteral("audioDevice")).toString().isEmpty());
    CHECK(row(desk).value(QStringLiteral("enabled")).toBool());
    CHECK(editor.setAudioDevice(screen, QStringLiteral("hdmi-0")).isEmpty());
    CHECK_FALSE(row(desk).value(QStringLiteral("enabled")).toBool());
    CHECK(editor.setEnabled(desk, true).isEmpty());
    CHECK(row(screen).value(QStringLiteral("audioDevice")).toString().isEmpty());

    // A sound output it no longer says it has is not connected.
    lobby.hardware.sound = {{"usb-0", "USB interface"}};
    lobby.reported_at = "2026-11-30T11:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    CHECK(row(desk).value(QStringLiteral("missing")).toBool());
}

TEST_CASE("A machine's SRT streams are set as this computer's are", "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");
    auto& editor = *machines.destinationEditor();
    editor.setMachine(machine);
    const auto row = [&](const QString& id) {
        for (const auto& v : editor.list(machine)) {
            if (v.toMap().value(QStringLiteral("id")) == id) {
                return v.toMap();
            }
        }
        return QVariantMap{};
    };

    const auto first = editor.add(machine, QStringLiteral("srt")).value(QStringLiteral("id")).toString();
    const auto second = editor.add(machine, QStringLiteral("srt")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(first.isEmpty());
    REQUIRE_FALSE(second.isEmpty());
    // Each waits on a port of its own, on; an address is never missing.
    CHECK(row(first).value(QStringLiteral("enabled")).toBool());
    CHECK(row(second).value(QStringLiteral("enabled")).toBool());
    CHECK(row(first).value(QStringLiteral("targetKey")) != row(second).value(QStringLiteral("targetKey")));
    CHECK_FALSE(row(first).value(QStringLiteral("missing")).toBool());

    // Sent to a receiver, as the editor sends it; what it cannot be is refused.
    CHECK(editor.setStream(first, {{QStringLiteral("mode"), QStringLiteral("caller")},
                                   {QStringLiteral("host"), QStringLiteral("studio.local")},
                                   {QStringLiteral("port"), 9000}})
              .isEmpty());
    const auto stream = row(first).value(QStringLiteral("stream")).toMap();
    CHECK(stream.value(QStringLiteral("mode")) == QStringLiteral("caller"));
    CHECK(row(first).value(QStringLiteral("targetKey")) == stream.value(QStringLiteral("address")));
    CHECK_FALSE(editor.setStream(first, {{QStringLiteral("port"), 0}}).isEmpty());
    CHECK_FALSE(editor.setStream(first, {{QStringLiteral("codec"), QStringLiteral("mpeg2")}}).isEmpty());
    // The machine's encoders are not known here: every codec is offered, and
    // its rates are those of a usual output's shape.
    CHECK(editor.streamCodecs().size() == 2);
    CHECK(editor.streamRates(first, 0, 1080).value(QStringLiteral("auto")).toInt()
          == editor.streamRates(first, 1920, 1080).value(QStringLiteral("auto")).toInt());

    // One stream to a receiver: the second sent there too takes it.
    CHECK(editor.setStream(second, {{QStringLiteral("mode"), QStringLiteral("caller")},
                                    {QStringLiteral("host"), QStringLiteral("studio.local")},
                                    {QStringLiteral("port"), 9000}})
              .isEmpty());
    CHECK_FALSE(row(first).value(QStringLiteral("enabled")).toBool());
    CHECK(row(second).value(QStringLiteral("enabled")).toBool());
}

TEST_CASE("Sending a program asks which output drives each destination, and what shows each device specific "
          "live source",
          "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Screen 1", 1920, 1080}, {"serial:L2", "Screen 2", 1920, 1080}};
    lobby.hardware.capture = {{"/dev/video0", "USB Camera"}};
    lobby.hardware.decklink = {{"deck-0", "DeckLink Mini"}};
    lobby.hardware.ndi = {"STUDIO (Camera 1)"};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");
    REQUIRE_FALSE(add_to(machines, machine, QStringLiteral("display")).isEmpty());  // Screen 1
    REQUIRE_FALSE(add_to(machines, machine, QStringLiteral("display")).isEmpty());  // Screen 2
    const auto dests = ids_of(table_of(machines, machine));

    const auto program = facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    auto outputs = repo.load_outputs(program);
    REQUIRE(outputs.size() == 1);
    const auto main = QString::fromStdString(outputs.front().id);

    // Never sent there: each destination takes the output in its place, in
    // order, until either runs out.
    auto plan = machines.sendPlan(program, machine);
    CHECK(ids_of(plan.value(QStringLiteral("outputs")).toList()) == QStringList{main});
    auto planned = plan.value(QStringLiteral("destinations")).toList();
    REQUIRE(ids_of(planned) == dests);
    CHECK(planned.at(0).toMap().value(QStringLiteral("output")) == main);
    CHECK(planned.at(1).toMap().value(QStringLiteral("output")).toString().isEmpty());

    // The live sources that want a device of the machine's own: a device
    // specific one, and a capture device of another computer's; an NDI
    // source shows itself.
    const auto add_live = [&](std::string_view kind, const std::string& name) {
        seventhslide::model::SignageEntry live;
        live.item_type = std::string(seventhslide::model::k_item_type_live);
        live.data = seventhslide::model::live_item_data({std::string(kind), name, {}});
        (void)repo.add_entry(program, live);
    };
    add_live(seventhslide::model::k_live_kind_device_specific, "Stage camera");
    add_live(seventhslide::model::k_live_kind_device_specific, "Stage camera");
    add_live(seventhslide::model::k_live_kind_ndi, "CHURCH (Camera 1)");
    add_live(seventhslide::model::k_live_kind_device, "Church webcam");
    plan = machines.sendPlan(program, machine);
    auto sources = plan.value(QStringLiteral("sources")).toList();
    REQUIRE(sources.size() == 2);
    const auto stage = sources.at(0).toMap();
    CHECK(stage.value(QStringLiteral("key")) == QStringLiteral("device_specific:Stage camera"));
    CHECK(stage.value(QStringLiteral("mapped")).isNull());
    CHECK(sources.at(1).toMap().value(QStringLiteral("kind")) == QStringLiteral("device"));
    // What it can show for one: its capture, DeckLink and NDI sources.
    CHECK(plan.value(QStringLiteral("sourceChoices")).toList().size() == 3);

    // A second output, to drive the other screen.
    const auto side = seventhslide::theme::new_output("Side", outputs, seventhslide::model::new_program_output_id());
    outputs.push_back(side);
    repo.save_outputs(program, outputs);
    const auto side_id = QString::fromStdString(side.id);

    // Sent (as the sync would), what it was sent with is kept for the
    // program on the machine.
    seventhslide::sync::Members members;
    members.library = seventhslide::db::library_uid(*facade.open_library().database());
    add_member(members, "lobby", "Lobby screen", Role::Signage);
    int sends = 0;
    SignageMachinesController::Network network;
    network.members = [&](const std::string&) { return std::optional(members); };
    network.found = [](const std::string&) { return std::map<std::string, SignageMachinesController::Heard>{}; };
    network.me = [](const std::string&) { return std::string("church"); };
    network.send = [&](const std::string&, const std::string&, const std::string&,
                       const std::shared_ptr<const seventhslide::signage::Edition>&,
                       const std::function<void(std::string)>& done) {
        ++sends;
        done({});
    };
    machines.set_network(network);
    const QVariantMap live{{stage.value(QStringLiteral("key")).toString(),
                            QVariantMap{{QStringLiteral("kind"), QStringLiteral("device")},
                                        {QStringLiteral("name"), QStringLiteral("/dev/video0")}}}};
    // Not to a destination the machine lacks, nor from an output the program
    // lacks, nor with nothing shown at all.
    CHECK_FALSE(machines.send(program, machine, {{QStringLiteral("gone"), main}}, {}).isEmpty());
    CHECK_FALSE(machines.send(program, machine, {{dests.at(0), QStringLiteral("gone")}}, {}).isEmpty());
    CHECK_FALSE(machines.send(program, machine, {{dests.at(0), QString()}}, {}).isEmpty());
    // Nor with a device it lacks: nothing of it is kept.
    CHECK_FALSE(machines
                    .send(program, machine, {{dests.at(0), main}},
                          {{stage.value(QStringLiteral("key")).toString(),
                            QVariantMap{{QStringLiteral("kind"), QStringLiteral("device")},
                                        {QStringLiteral("name"), QStringLiteral("/dev/video9")}}}})
                    .isEmpty());
    CHECK(repo.load_routes(program, "lobby").empty());
    CHECK(repo.load_sources(program, "lobby").empty());
    REQUIRE(machines.send(program, machine, {{dests.at(0), side_id}, {dests.at(1), main}}, live).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return sends == 1; }, 10000));
    CHECK(repo.load_routes(program, "lobby")
          == std::map<std::string, std::string>{{dests.at(0).toStdString(), side.id},
                                                {dests.at(1).toStdString(), main.toStdString()}});
    plan = machines.sendPlan(program, machine);
    planned = plan.value(QStringLiteral("destinations")).toList();
    CHECK(planned.at(0).toMap().value(QStringLiteral("output")) == side_id);
    CHECK(planned.at(1).toMap().value(QStringLiteral("output")) == main);
    CHECK(plan.value(QStringLiteral("sources")).toList().at(0).toMap().value(QStringLiteral("mapped")).toMap()
              .value(QStringLiteral("name"))
          == QStringLiteral("/dev/video0"));
    // The edition shows each output on what it drives.
    const auto shown = repo.load_destinations(program, "lobby");
    CHECK(shown.at(side.id).at(0).value("key", std::string()) == "serial:L1");
    CHECK(shown.at(main.toStdString()).at(0).value("key", std::string()) == "serial:L2");

    // Sources: not a device it lacks, nor for a source the program does not
    // show; an NDI source may be anywhere on its network, and none takes the
    // pick away.
    const auto key = stage.value(QStringLiteral("key")).toString();
    const QVariantMap routes{{dests.at(0), side_id}, {dests.at(1), main}};
    const auto send_showing = [&](const QString& source, const QString& kind, const QString& name) {
        return machines.send(program, machine, routes,
                             {{source, QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("name"), name}}}});
    };
    const auto mapped = [&] {
        return machines.sources(program, machine).front().toMap().value(QStringLiteral("mapped"));
    };
    CHECK_FALSE(send_showing(QStringLiteral("ndi:ELSEWHERE"), QStringLiteral("ndi"), QStringLiteral("STUDIO (Camera 1)"))
                    .isEmpty());
    CHECK(send_showing(key, QStringLiteral("ndi"), QStringLiteral("HALL (Camera 2)")).isEmpty());
    CHECK(mapped().toMap().value(QStringLiteral("name")) == QStringLiteral("HALL (Camera 2)"));
    CHECK(send_showing(key, {}, {}).isEmpty());
    CHECK(mapped().isNull());
    REQUIRE(seventhslide::test::wait_until([&] { return sends == 3; }, 10000));

    // An output deleted takes its routes; a destination removed, its own.
    repo.save_outputs(program, {outputs.front()});
    CHECK(repo.load_routes(program, "lobby").size() == 1);
    REQUIRE(machines.destinationEditor()->remove(dests.at(1)).isEmpty());
    CHECK(repo.load_routes(program, "lobby").empty());
    machines.set_network({});
}

TEST_CASE("Never sent there, a sound device plays the first output and the screens take the outputs in turn",
          "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Screen 1", 1920, 1080}, {"serial:L2", "Screen 2", 1920, 1080}};
    lobby.hardware.sound = {{"usb-0", "USB interface"}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();
    const auto machine = QStringLiteral("lobby");
    REQUIRE_FALSE(add_to(machines, machine, QStringLiteral("display")).isEmpty());
    REQUIRE_FALSE(add_to(machines, machine, QStringLiteral("audio")).isEmpty());
    REQUIRE_FALSE(add_to(machines, machine, QStringLiteral("display")).isEmpty());

    const auto program = facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    auto outputs = repo.load_outputs(program);
    REQUIRE(outputs.size() == 1);
    const auto side = seventhslide::theme::new_output("Side", outputs, seventhslide::model::new_program_output_id());
    outputs.push_back(side);
    repo.save_outputs(program, outputs);

    const auto planned = machines.sendPlan(program, machine).value(QStringLiteral("destinations")).toList();
    REQUIRE(planned.size() == 3);
    const auto output_of = [&planned](int i) {
        return planned.at(i).toMap().value(QStringLiteral("output")).toString().toStdString();
    };
    CHECK(planned.at(1).toMap().value(QStringLiteral("type")) == QStringLiteral("audio"));
    CHECK(output_of(0) == outputs.front().id);
    CHECK(output_of(1) == outputs.front().id);
    CHECK(output_of(2) == side.id);
}

TEST_CASE("An editor sends any machine of the library a program, and sees what it was sent against what it plays",
          "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    auto& db = *facade.open_library().database();
    const auto uid = seventhslide::db::library_uid(db);
    const auto program = facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    const auto program_uid = SignageRepository(db).get_program(program)->uid;
    REQUIRE_FALSE(program_uid.empty());

    seventhslide::sync::Members list;
    list.library = uid;
    add_member(list, "lobby", "Lobby screen", Role::Signage);
    add_member(list, "church", "Church PC", Role::Editor);
    // Not connected here: it is sent to all the same.
    std::map<std::string, SignageMachinesController::Heard> found;
    const auto key = seventhslide::crypto::SigningKey::generate();
    std::shared_ptr<const seventhslide::signage::Edition> sent;
    SignageMachinesController::Network network;
    network.members = [&](const std::string&) { return std::optional(list); };
    network.found = [&](const std::string&) { return found; };
    network.me = [](const std::string&) { return std::string("church"); };
    // As the sync does: a Send kept in the library.
    network.send = [&](const std::string& library, const std::string& machine, const std::string& program_id,
                       std::shared_ptr<const seventhslide::signage::Edition> edition,
                       std::function<void(std::string)> done) {
        CHECK(library == uid);
        CHECK(machine == "lobby");
        seventhslide::signage::Send send;
        send.uid = seventhslide::signage::new_send_uid();
        send.library = library;
        send.machine = machine;
        if (edition) {
            CHECK(program_id == edition->index.program);
            send.program = program_id;
            send.edition = edition->hash;
        }
        // Dated as the app dates one: after the newest, in the same millisecond too.
        const auto newest = SignageRepository(db).newest_send(machine, false);
        send.sent_at = seventhslide::signage::next_send_time(newest ? std::string_view(newest->sent_at)
                                                                    : std::string_view());
        send.sender = "church";
        SignageRepository(db).add_send(seventhslide::signage::send_row(send, key, edition.get()));
        sent = std::move(edition);
        done({});
    };
    machines.set_network(network);
    const auto lobby = [&] {
        for (const auto& m : machines.all()) {
            if (m.toMap().value(QStringLiteral("machine")) == QStringLiteral("lobby")) {
                return m.toMap();
            }
        }
        return QVariantMap{};
    };

    // Sent: the edition this computer makes, for that machine, wherever it is.
    REQUIRE(lobby().value(QStringLiteral("sent")).isNull());
    const auto dest = add_to(machines, QStringLiteral("lobby"), QStringLiteral("ndi"));
    REQUIRE_FALSE(dest.isEmpty());
    const auto output = QString::fromStdString(SignageRepository(db).load_outputs(program).front().id);
    REQUIRE(machines.send(program, QStringLiteral("lobby"), {{dest, output}}, {}).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return sent != nullptr; }, 10000));
    CHECK(sent->index.program == program_uid);
    CHECK(sent->index.machine == "lobby");
    REQUIRE(seventhslide::test::wait_until(
        [&] { return lobby().value(QStringLiteral("sent")).toMap().value(QStringLiteral("programId")) == program; },
        10000));
    auto was_sent = lobby().value(QStringLiteral("sent")).toMap();
    CHECK(was_sent.value(QStringLiteral("mine")).toBool());
    CHECK(was_sent.value(QStringLiteral("name")) == QStringLiteral("Lobby"));
    CHECK(was_sent.value(QStringLiteral("fromName")) == QStringLiteral("Church PC"));
    REQUIRE(seventhslide::test::wait_until([&] { return lobby().value(QStringLiteral("upToDate")) == QVariant(true); },
                                           10000));
    CHECK_FALSE(lobby().value(QStringLiteral("delivered")).toBool());

    // Heard through the server, it plays it: delivered.
    found["lobby"] = {{{"name", "Lobby screen"},
                       {"playing",
                        {{"program", program_uid},
                         {"edition", sent->hash},
                         {"name", "Lobby"},
                         {"from", "church"},
                         {"from_name", "Church PC"},
                         {"received_at", "2026-11-30T09:00:00Z"},
                         {"send", was_sent.value(QStringLiteral("send")).toString().toStdString()}}}},
                      false,
                      "Church server",
                      "2026-11-30T09:01:00Z"};
    machines.refresh();
    CHECK_FALSE(lobby().value(QStringLiteral("found")).toBool());
    CHECK(lobby().value(QStringLiteral("heardThrough")) == QStringLiteral("Church server"));
    CHECK(lobby().value(QStringLiteral("delivered")).toBool());
    CHECK(lobby().value(QStringLiteral("playing")).toMap().value(QStringLiteral("programId")).toLongLong() == program);

    // Changed here since (the app's edit watch says so): changes not sent,
    // until it is sent again.
    REQUIRE(facade.programs()->renameProgram(program, QStringLiteral("Front lobby")).isEmpty());
    machines.library_changed();
    REQUIRE(seventhslide::test::wait_until([&] { return lobby().value(QStringLiteral("upToDate")) == QVariant(false); },
                                           10000));
    const auto before = sent->hash;
    REQUIRE(machines.send(program, QStringLiteral("lobby"), {{dest, output}}, {}).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return sent->hash != before; }, 10000));
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            return lobby().value(QStringLiteral("sent")).toMap().value(QStringLiteral("edition"))
                   == QString::fromStdString(sent->hash);
        },
        10000));
    // Not played yet: on its way.
    CHECK_FALSE(lobby().value(QStringLiteral("delivered")).toBool());

    // Its program deleted here: never up to date.
    REQUIRE(facade.programs()->deleteProgram(program).isEmpty());
    machines.library_changed();
    machines.refresh();
    CHECK(lobby().value(QStringLiteral("sent")).toMap().value(QStringLiteral("gone")).toBool());
    CHECK_FALSE(lobby().value(QStringLiteral("upToDate")).isValid());

    // A Stop.
    const auto stopped = [&] {
        return lobby().value(QStringLiteral("sent")).toMap().value(QStringLiteral("stop")).toBool();
    };
    CHECK_FALSE(stopped());
    CHECK(machines.stop(QStringLiteral("lobby")).isEmpty());
    REQUIRE(seventhslide::test::wait_until(stopped, 10000));

    // One whose changes are sent by themselves: its machines are sent the
    // Stop as it is deleted.
    const auto other = facade.programs()->createProgram(QStringLiteral("Hall")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.programs()->setAutoSend(other, true).isEmpty());
    const auto its_output = QString::fromStdString(SignageRepository(db).load_outputs(other).front().id);
    REQUIRE(machines.send(other, QStringLiteral("lobby"), {{dest, its_output}}, {}).isEmpty());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return lobby().value(QStringLiteral("sent")).toMap().value(QStringLiteral("programId")) == other; }, 10000));
    REQUIRE(facade.programs()->deleteProgram(other).isEmpty());
    REQUIRE(seventhslide::test::wait_until(stopped, 10000));
    machines.set_network({});
}

TEST_CASE("Two machines sent a program since deleted are each listed as such", "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    auto& db = *facade.open_library().database();
    const auto uid = seventhslide::db::library_uid(db);
    const auto program =
        facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    seventhslide::sync::Members list;
    list.library = uid;
    add_member(list, "church", "Church PC", Role::Editor);
    const auto key = seventhslide::crypto::SigningKey::generate();
    SignageMachinesController::Network network;
    network.members = [&](const std::string&) { return std::optional(list); };
    network.found = [](const std::string&) { return std::map<std::string, SignageMachinesController::Heard>{}; };
    network.me = [](const std::string&) { return std::string("church"); };
    network.send = [&](const std::string& library, const std::string& machine, const std::string& program_id,
                       const std::shared_ptr<const seventhslide::signage::Edition>& edition,
                       const std::function<void(std::string)>& done) {
        seventhslide::signage::Send send;
        send.uid = seventhslide::signage::new_send_uid();
        send.library = library;
        send.machine = machine;
        send.program = program_id;
        send.edition = edition->hash;
        // Dated as the app dates one: after the newest, in the same millisecond too.
        const auto newest = SignageRepository(db).newest_send(machine, false);
        send.sent_at = seventhslide::signage::next_send_time(newest ? std::string_view(newest->sent_at)
                                                                    : std::string_view());
        send.sender = "church";
        SignageRepository(db).add_send(seventhslide::signage::send_row(send, key, edition.get()));
        done({});
    };
    const std::vector<QString> ids{QStringLiteral("hall"), QStringLiteral("lobby"), QStringLiteral("porch")};
    for (const auto& id : ids) {
        add_member(list, id.toStdString(), id.toStdString(), Role::Signage);
    }
    machines.set_network(network);
    const auto row = [&](const QString& id) {
        for (const auto& m : machines.all()) {
            if (m.toMap().value(QStringLiteral("machine")) == id) {
                return m.toMap();
            }
        }
        return QVariantMap{};
    };
    const auto output = QString::fromStdString(SignageRepository(db).load_outputs(program).front().id);
    // Another program, to see its comparison with the others'.
    const auto kept = facade.programs()->createProgram(QStringLiteral("Yard")).value(QStringLiteral("id")).toLongLong();
    const auto kept_output = QString::fromStdString(SignageRepository(db).load_outputs(kept).front().id);
    const QString yard = QStringLiteral("yard");
    add_member(list, "yard", "Yard screen", Role::Signage);
    machines.refresh();
    const auto send = [&](const QString& id, qint64 which, const QString& out) {
        const auto dest = add_to(machines, id, QStringLiteral("ndi"));
        REQUIRE(machines.send(which, id, {{dest, out}}, {}).isEmpty());
        REQUIRE(seventhslide::test::wait_until(
            [&] { return row(id).value(QStringLiteral("upToDate")) == QVariant(true); }, 10000));
    };
    for (const auto& id : ids) {
        send(id, program, output);
    }
    send(yard, kept, kept_output);

    REQUIRE(facade.programs()->renameProgram(kept, QStringLiteral("Back yard")).isEmpty());
    REQUIRE(facade.programs()->deleteProgram(program).isEmpty());
    machines.library_changed();
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            return std::ranges::all_of(ids, [&](const QString& id) {
                return row(id).value(QStringLiteral("sent")).toMap().value(QStringLiteral("gone")).toBool()
                       && !row(id).value(QStringLiteral("upToDate")).isValid();
            });
        },
        10000));
    REQUIRE(seventhslide::test::wait_until(
        [&] { return row(yard).value(QStringLiteral("upToDate")) == QVariant(false); }, 10000));
    CHECK(machines.all().size() == 4);
    machines.set_network({});
}

TEST_CASE("The Signage page says what each machine runs, and an editor tells it when to update", "[app][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& machines = *facade.signageMachines();
    const auto uid = seventhslide::db::library_uid(*facade.open_library().database());
    SignageRepository repo(*facade.open_library().database());
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.hardware.displays = {{"serial:L1", "Lobby TV", 1920, 1080}};
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(repo.record_machine(lobby));
    machines.refresh();

    // Without sync, there is nothing to tell it over.
    CHECK_FALSE(machines.updateNow(QStringLiteral("lobby")).isEmpty());
    CHECK_FALSE(machines.checkNow(QStringLiteral("lobby")).isEmpty());
    CHECK_FALSE(machines.setUpdateAutomatic(QStringLiteral("lobby"), false).isEmpty());
    CHECK_FALSE(machines.setUpdateHours(QStringLiteral("lobby"), {}, {}).isEmpty());
    CHECK_FALSE(machines.setUpdateChannel(QStringLiteral("lobby"), true).isEmpty());

    std::map<std::string, SignageMachinesController::Heard> found;
    std::vector<std::string> told;
    std::vector<seventhslide::update::UpdateSettings> set;
    SignageMachinesController::Network network;
    network.members = [&](const std::string& id) {
        seventhslide::sync::Members list;
        list.library = uid;
        add_member(list, "lobby", "Lobby screen", Role::Signage);
        return id == uid ? std::optional(list) : std::nullopt;
    };
    network.found = [&](const std::string&) { return found; };
    network.update_now = [&](const std::string& library, const std::string& machine, const std::string& version) {
        CHECK(library == uid);
        told.push_back(machine + " " + version);
        return std::string();
    };
    network.check_updates = [&](const std::string& library, const std::string& machine) {
        CHECK(library == uid);
        told.push_back(machine + " check");
        return std::string();
    };
    network.set_update_settings = [&](const std::string& library, const std::string& machine,
                                      const seventhslide::update::UpdateSettings& to) {
        CHECK(library == uid);
        CHECK(machine == "lobby");
        set.push_back(to);
        return std::string("It is not connected.");
    };
    machines.set_network(std::move(network));
    const auto row = [&] { return listed(machines, QStringLiteral("lobby")); };
    CHECK(row().value(QStringLiteral("versions")).toString().isEmpty());
    CHECK(row().value(QStringLiteral("update")).toMap().isEmpty());
    CHECK_FALSE(row().value(QStringLiteral("updateHours")).isValid());

    const std::string ours(seventhslide::version_string());
    found["lobby"] = {{{"app", "0.0.1"},
                       {"update", {{"state", "waiting"}, {"version", ours}, {"why", ""}, {"from", "02:00"},
                                   {"channel", "stable"}, {"checking", true}, {"checked", "2026-11-30T09:00:00Z"},
                                   {"trouble", "None."}}},
                       {"update_settings", {{"automatic", false}, {"hours", {{"from", "02:00"}, {"to", "05:00"}}}}}},
                      true, {}, {}};
    machines.refresh();
    CHECK(row().value(QStringLiteral("versions")) == QStringLiteral("older"));
    CHECK_FALSE(row().value(QStringLiteral("otherProtocol")).toBool());
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("state")) == QStringLiteral("waiting"));
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("from")) == QStringLiteral("02:00"));
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("channel")) == QStringLiteral("stable"));
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("checking")).toBool());
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("checked"))
          == QStringLiteral("2026-11-30T09:00:00Z"));
    CHECK(row().value(QStringLiteral("update")).toMap().value(QStringLiteral("trouble")) == QStringLiteral("None."));
    CHECK_FALSE(row().value(QStringLiteral("updateAutomatic")).toBool());
    CHECK(row().value(QStringLiteral("updateHours")).toMap().value(QStringLiteral("to")) == QStringLiteral("05:00"));
    // Told to update to what it says it may, and one setting alone changes.
    CHECK(machines.updateNow(QStringLiteral("lobby")).isEmpty());
    CHECK(machines.checkNow(QStringLiteral("lobby")).isEmpty());
    CHECK(told == std::vector<std::string>{"lobby " + ours, "lobby check"});
    told.clear();
    // What the sync says of it is said on.
    CHECK(machines.setUpdateAutomatic(QStringLiteral("lobby"), true) == QStringLiteral("It is not connected."));
    CHECK_FALSE(machines.setUpdateHours(QStringLiteral("lobby"), {}, {}).isEmpty());
    const seventhslide::update::UpdateHours night{2 * 60, 5 * 60};
    CHECK(set
          == std::vector<seventhslide::update::UpdateSettings>{{true, night}, {false, std::nullopt}});
    // Its channel, the others as they are.
    CHECK(machines.setUpdateChannel(QStringLiteral("lobby"), true) == QStringLiteral("It is not connected."));
    CHECK(set.back() == seventhslide::update::UpdateSettings{false, night, seventhslide::update::Channel::beta});
    set.clear();
    for (const auto& [app, versions] :
         std::map<std::string, QString>{{ours, QStringLiteral("same")}, {"99.0.0", QStringLiteral("newer")}, {"x", {}}}) {
        found["lobby"].status = {{"app", app}, {"update", 4}, {"update_settings", "soon"}};
        machines.refresh();
        CHECK(row().value(QStringLiteral("versions")).toString() == versions);
        CHECK(row().value(QStringLiteral("update")).toMap().isEmpty());
        CHECK(row().value(QStringLiteral("updateAutomatic")).toBool());
        CHECK_FALSE(row().value(QStringLiteral("updateHours")).isValid());
    }
    // One of another protocol says what it runs, and what it has stays as it
    // was last recorded.
    found["lobby"] = {{{"app", "0.0.1"}}, false, {}, {}, true};
    machines.refresh();
    CHECK(row().value(QStringLiteral("otherProtocol")).toBool());
    CHECK(row().value(QStringLiteral("versions")) == QStringLiteral("older"));
    CHECK(row().value(QStringLiteral("hardware")).toMap().value(QStringLiteral("displays")).toList().size() == 1);

    CHECK(machines.updateNow(QStringLiteral("lobby")).isEmpty());
    CHECK(told == std::vector<std::string>{"lobby "});
    CHECK_FALSE(
        machines.setUpdateHours(QStringLiteral("lobby"), QStringLiteral("22:00"), QStringLiteral("05:30")).isEmpty());
    CHECK(set
          == std::vector<seventhslide::update::UpdateSettings>{
              {true, seventhslide::update::UpdateHours{22 * 60, 5 * 60 + 30}}});
    // No hours, or half of them: told nothing.
    CHECK_FALSE(machines.setUpdateHours(QStringLiteral("lobby"), QStringLiteral("02:00"), QStringLiteral("02:00")).isEmpty());
    CHECK_FALSE(machines.setUpdateHours(QStringLiteral("lobby"), QStringLiteral("02:00"), {}).isEmpty());
    CHECK(set.size() == 1);
    machines.set_network({});
}
