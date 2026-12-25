// Adding a signage machine from Settings › Sync (AddMachineDialog, over
// ``sync.pairing``): a computer's window and a machine on its network, over
// real connections.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "operator_ui.hpp"
#include "signage_machine_test_helpers.hpp"
#include "sync_controller.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/version.hpp>

#include <QHostAddress>
#include <QQuickItem>
#include <QSignalSpy>
#include <QTest>
#include <QVariant>

#include <memory>
#include <string>
#include <utility>

using seventhslide::app::SessionFacade;
using seventhslide::app::SyncController;
using seventhslide::machine::Machine;
using seventhslide::test::OperatorUi;
using seventhslide::test::wait_until;
using namespace seventhslide::test::signage_machine;

namespace {

constexpr auto k_password = "lilies of the field";

/// The church's computer, its library online, and a machine that belongs to
/// none, each hearing the other.
struct Pair {
    seventhslide::test::TempDir dir;
    SessionFacade facade;
    std::unique_ptr<SyncController> sync;
    seventhslide::model::MachineHardware hardware = screens(1);
    std::unique_ptr<Machine> machine;

    Pair()
    {
        facade.load_libraries(dir.path / "church");
        SyncController::Options o;
        o.data_dir = dir.path / "church";
        o.listen = QHostAddress::LocalHost;
        o.port = 0;
        o.box_params = seventhslide::crypto::k_box_params_quick;
        o.discovery.port = 0;
        o.discovery.targets = {{QHostAddress::LocalHost, 9}};
        o.discovery.interval_ms = 300;
        sync = std::make_unique<SyncController>(facade, o);
        REQUIRE(facade.open_active_library());
        seventhslide::db::FontRepository(*facade.open_library().database()).note_bundled_taken();
        QSignalSpy finished(sync.get(), &SyncController::finished);
        REQUIRE(sync->putOnline(QString::fromUtf8(k_password)).isEmpty());
        REQUIRE(wait_until([&] { return !finished.isEmpty(); }, 30000));
        REQUIRE(sync->open_sync() != nullptr);

        auto options = options_in(dir.path / "machine", &hardware);
        // A new code at once, even after a wrong one.
        options.pairing.between_ms = 0;
        machine = std::make_unique<Machine>(std::move(options));
        sync->node().discovery()->set_targets(
            {{QHostAddress::LocalHost, machine->node().discovery()->port()}});
        machine->node().discovery()->set_targets(
            {{QHostAddress::LocalHost, sync->node().discovery()->port()}});
    }
};

}  // namespace

TEST_CASE("Adding a signage machine: a wrong code or password is said in the window, which stays open to try again, "
          "and the machine joins by the right ones",
          "[ui][signage][pairing]")
{
    seventhslide::test::ensure_qt_application();
    Pair p;
    OperatorUi ui(p.facade, QStringLiteral("songs"), p.sync.get());
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openPage", Q_ARG(QVariant, QStringLiteral("sync"))));
    QObject* state = seventhslide::test::qml_object(settings, "SettingsSyncState");
    REQUIRE(state != nullptr);
    REQUIRE(QMetaObject::invokeMethod(state, "addSignageAsked"));
    QObject* dialog = ui.find_component("AddMachineDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(dialog->property("open").toBool());
    const auto prop = [&](const char* name) { return dialog->property(name); };
    const auto submit = [&] { REQUIRE(QMetaObject::invokeMethod(dialog, "submit")); };

    // The code and the password may be typed before any machine is picked.
    for (const char* field : {"pairingCodeField", "pairingPasswordField"}) {
        const auto* item = dialog->findChild<QQuickItem*>(QString::fromUtf8(field));
        REQUIRE(item != nullptr);
        CHECK(item->isVisible());
        CHECK(item->isEnabled());
    }
    REQUIRE(dialog->setProperty("password", QString::fromUtf8(k_password)));

    // It is found, and picked, shows a code; the password typed stays.
    REQUIRE(wait_until([&] { return prop("machines").toList().size() == 1; }, 20000));
    const auto found = prop("machines").toList().front().toMap();
    CHECK(found.value(QStringLiteral("name")) == QStringLiteral("Lobby screen"));
    CHECK(found.value(QStringLiteral("address")) == QStringLiteral("127.0.0.1"));
    CHECK(found.value(QStringLiteral("version")) == QString::fromStdString(std::string(seventhslide::version_string())));
    REQUIRE(QMetaObject::invokeMethod(dialog, "pick", Q_ARG(QVariant, found.value(QStringLiteral("machine")))));
    REQUIRE(wait_until([&] { return prop("showing").toBool() && !p.machine->pairing().code().isEmpty(); }, 20000));
    const auto code = p.machine->pairing().code();
    CHECK(prop("password").toString() == QString::fromUtf8(k_password));
    CHECK_FALSE(prop("acceptEnabled").toBool());

    // Picked again while it shows its code: nothing typed is cleared, and it
    // shows the same code.
    REQUIRE(dialog->setProperty("code", QStringLiteral("12")));
    REQUIRE(QMetaObject::invokeMethod(dialog, "pick", Q_ARG(QVariant, found.value(QStringLiteral("machine")))));
    CHECK(prop("code").toString() == QStringLiteral("12"));
    CHECK(prop("password").toString() == QString::fromUtf8(k_password));
    CHECK(prop("showing").toBool());
    CHECK(p.machine->pairing().code() == code);

    // The screen names this computer's key, and the window says which it is.
    CHECK(p.machine->pairing().key() == p.sync->pairing()->key());
    const auto* key_line = dialog->findChild<QQuickItem*>(QStringLiteral("pairingKey"));
    REQUIRE(key_line != nullptr);
    CHECK(key_line->isVisible());
    CHECK(key_line->property("text").toString().contains(p.sync->pairing()->key()));

    // Not a code: said at once, nothing sent, the code still shown.
    REQUIRE(dialog->setProperty("code", QStringLiteral("123")));
    REQUIRE(prop("acceptEnabled").toBool());
    submit();
    CHECK_FALSE(prop("adding").toBool());
    CHECK_FALSE(prop("error").toString().isEmpty());
    CHECK(prop("showing").toBool());
    CHECK(p.machine->pairing().code() == code);

    // Not the code: said, and the machine shows it no more.
    REQUIRE(dialog->setProperty("code",
                                code == QStringLiteral("123456") ? QStringLiteral("654321") : QStringLiteral("123456")));
    submit();
    CHECK(prop("error").toString().isEmpty());
    REQUIRE(wait_until([&] { return !prop("adding").toBool(); }, 30000));
    CHECK(prop("open").toBool());
    CHECK_FALSE(prop("error").toString().isEmpty());
    CHECK_FALSE(prop("showing").toBool());
    CHECK(p.machine->pairing().code().isEmpty());
    CHECK_FALSE(p.machine->library().has_value());

    // Picked again, it shows a new one.
    REQUIRE(QMetaObject::invokeMethod(dialog, "pick", Q_ARG(QVariant, found.value(QStringLiteral("machine")))));
    REQUIRE(wait_until([&] { return prop("showing").toBool() && !p.machine->pairing().code().isEmpty(); }, 20000));
    CHECK(prop("code").toString().isEmpty());
    const auto shown = p.machine->pairing().code();

    // The code, but not the password: said once it is known, and the code
    // stays typed.
    REQUIRE(dialog->setProperty("code", shown));
    REQUIRE(dialog->setProperty("password", QStringLiteral("not this one")));
    submit();
    CHECK(prop("error").toString().isEmpty());
    CHECK(prop("adding").toBool());
    CHECK_FALSE(prop("acceptEnabled").toBool());
    REQUIRE(wait_until([&] { return !prop("adding").toBool(); }, 30000));
    CHECK(prop("open").toBool());
    CHECK_FALSE(prop("error").toString().isEmpty());
    CHECK(prop("showing").toBool());
    CHECK(p.machine->pairing().proven());
    CHECK(p.machine->pairing().code() == shown);

    // Both: it joins, the window closes, and no password is left in it.
    REQUIRE(dialog->setProperty("password", QString::fromUtf8(k_password)));
    submit();
    REQUIRE(wait_until([&] { return !prop("open").toBool(); }, 30000));
    REQUIRE(p.machine->library().has_value());
    CHECK(prop("password").toString().isEmpty());
    CHECK(settings->property("errorText").toString().isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
