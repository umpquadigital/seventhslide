// Configure Programs' pages, Program Settings, Send, the Service
// panel and Controller with a program open, and Settings › Signage, as the
// operator works them.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "facade_all.hpp"
#include "glyphs.hpp"
#include "live_library_controller.hpp"
#include "operator_ui.hpp"
#include "release_notes.hpp"
#include "rundown_adds.hpp"
#include "signage_machines_controller.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/update/update_settings.hpp>
#include <seventhslide/version.hpp>

#include <nlohmann/json.hpp>

#include <QQuickItem>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariant>

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

using namespace seventhslide::test::rundown_adds;

using Catch::Matchers::ContainsSubstring;
using seventhslide::db::SignageRepository;
using seventhslide::test::OperatorUi;
using seventhslide::test::call;
using seventhslide::test::need_qml_object;
using seventhslide::test::visible_named;
using namespace seventhslide::test::ui;

namespace {

/// The item named ``name`` in ``root``'s visual tree, shown or not; null
/// for none.
QQuickItem* item_named(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name) {
        return root;
    }
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* found = item_named(child, name)) {
            return found;
        }
    }
    return nullptr;
}

}  // namespace

TEST_CASE("Configure Programs deletes a service or a program once asked", "[ui][services][signage]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto service = facade.library()->createService(QStringLiteral("Vespers"));
    REQUIRE(service > 0);
    OperatorUi ui(facade);
    QObject* window = ui.find_component("ServicePickerDialog");
    const auto say_yes = [window](const char* title) {
        QObject* ask = seventhslide::test::dialog_titled(window, QString::fromLatin1(title));
        REQUIRE(ask != nullptr);
        REQUIRE(ask->property("open").toBool());
        CHECK(ask->property("acceptLabel").toString() == QStringLiteral("Delete"));
        CHECK(ask->property("danger").toBool());
        REQUIRE(QMetaObject::invokeMethod(ask, "submit"));
        CHECK_FALSE(ask->property("open").toBool());
    };

    call(window, "showPage", QStringLiteral("services"));
    call(need_qml_object(window, "ServicesState"), "beginDelete", QVariant::fromValue<qint64>(service),
         QStringLiteral("Vespers"));
    CHECK_FALSE(facade.library()->serviceDetails(service).isEmpty());
    say_yes("Delete service");
    CHECK(facade.library()->serviceDetails(service).isEmpty());

    call(window, "showPage", QStringLiteral("signage"));
    QObject* page = need_qml_object(window, "SignageProgramsPage");
    call(page, "createProgram");
    REQUIRE(facade.programs()->programs().size() == 1);
    call(ui.find_component("ProgramSettingsDialog"), "close");
    call(page, "beginDelete");
    CHECK(facade.programs()->programs().size() == 1);
    say_yes("Delete program");
    CHECK(facade.programs()->programs().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("A program is made, named and opened from Configure Programs, and Exit closes it",
          "[ui][signage]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    auto* content = ui.window()->contentItem();
    CHECK(visible_named(content, "exitProgramButton") == nullptr);

    QObject* window = ui.find_component("ServicePickerDialog");
    call(window, "showPage", QStringLiteral("signage"));
    CHECK(window->property("page") == QStringLiteral("signage"));
    QObject* page = need_qml_object(window, "SignageProgramsPage");
    CHECK(page->property("editable").toBool());

    // New: a program, and its settings over the window, its name to type.
    call(page, "createProgram");
    REQUIRE(facade.programs()->programs().size() == 1);
    const auto id = page->property("selectedId").toLongLong();
    QObject* settings = ui.find_component("ProgramSettingsDialog");
    CHECK(settings->property("open").toBool());
    settings->setProperty("draftName", QStringLiteral("Lobby"));
    settings->setProperty("draftZone", QStringLiteral("Europe/London"));
    auto* auto_send = visible_named(qobject_cast<QQuickItem*>(settings), "programAutoSendSwitch");
    REQUIRE(auto_send != nullptr);
    CHECK_FALSE(auto_send->property("checked").toBool());
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(auto_send));
    QTest::qWait(20);
    CHECK(auto_send->property("checked").toBool());
    const int showing = window->property("showing").toInt();
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    // Back from it, the Services window reads its rows again and has the keys.
    CHECK(window->property("showing").toInt() == showing + 1);
    CHECK(qobject_cast<QQuickItem*>(window)->hasActiveFocus());
    const auto saved = facade.programs()->program(id);
    CHECK(saved.value(QStringLiteral("name")) == QStringLiteral("Lobby"));
    CHECK(saved.value(QStringLiteral("timeZone")) == QStringLiteral("Europe/London"));
    CHECK(saved.value(QStringLiteral("autoSend")).toBool());

    // Open: the window closes, and the program is the show worked.
    call(window, "openSelected");
    QTest::qWait(50);
    CHECK_FALSE(window->property("open").toBool());
    CHECK(facade.openProgramId() == id);
    CHECK(&facade.shown_show() != &facade.library_show());
    CHECK(visible_named(content, "exitProgramButton") != nullptr);

    // Its entries each play on the stack their Item Settings give: with two
    // stacks, the toolbar sets none, and nothing is armed to send to.
    REQUIRE(facade.shown_show().stacks()->addStack(QStringLiteral("Side")).isEmpty());
    QTest::qWait(20);
    REQUIRE(facade.shown_show().stacks()->stacks().size() == 2);
    const QObject* panel = ui.find_component("ServicePanel");
    REQUIRE(panel != nullptr);
    CHECK_FALSE(panel->property("itemStacksShown").toBool());
    CHECK(visible_named(content, "serviceSendButton") == nullptr);
    CHECK(visible_named(content, "stackTargetButton") == nullptr);
    CHECK(visible_named(content, "messageButton") == nullptr);
    const auto side = facade.shown_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(facade.shown_show().stacks()->removeStack(side).isEmpty());
    QTest::qWait(20);

    // The menu beside its name has Configure programs, and nothing of a service's.
    auto* name_menu = visible_named(content, "serviceMenuButton");
    REQUIRE(name_menu != nullptr);
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(name_menu));
    const auto menu_row = [&](const char* text) {
        return seventhslide::test::visible_text_under(content, QString::fromUtf8(text));
    };
    REQUIRE(seventhslide::test::wait_until([&] { return menu_row("Configure programs") != nullptr; }, 5000));
    CHECK(menu_row("Edit service") == nullptr);
    CHECK(menu_row("Close service") == nullptr);
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(menu_row("Configure programs")));
    CHECK(window->property("open").toBool());
    CHECK(window->property("page") == QStringLiteral("signage"));
    call(window, "close");
    REQUIRE(seventhslide::test::wait_until([&] { return !window->property("open").toBool(); }, 5000));

    // The Output window's pages, each with a glyph the app has: a program's
    // outputs are previewed here only, and have no Destinations page; the
    // library's have.
    QObject* output = ui.find_component("OutputEditDialog");
    const auto output_pages = [&] {
        ui.open_output(QString::fromStdString(facade.shown_show().session().outputs().front().name),
                       QStringLiteral("general"));
        QTest::qWait(20);
        QObject* box = need_qml_object(output, "WindowShell");
        QStringList ids;
        for (const auto& tab : box->property("pages").toList()) {
            const auto entry = tab.toMap();
            ids.push_back(entry.value(QStringLiteral("id")).toString());
            INFO("page: " << ids.back().toStdString());
            CHECK(seventhslide::app::glyphs::find(entry.value(QStringLiteral("icon")).toString().toStdString())
                  != nullptr);
        }
        REQUIRE(QMetaObject::invokeMethod(output, "close"));
        return ids;
    };
    const QStringList pages{QStringLiteral("general"), QStringLiteral("song"), QStringLiteral("bible"),
                            QStringLiteral("media"), QStringLiteral("bg")};
    CHECK(output_pages() == pages);
    facade.closeProgram();
    QTest::qWait(20);
    CHECK(output_pages() == pages + QStringList{QStringLiteral("destinations")});
    REQUIRE(facade.openProgram(id).isEmpty());
    QTest::qWait(20);

    // Settings' Stacks page has each stack's Loop, for the program's.
    QObject* app_settings = ui.find_component("AppSettingsDialog");
    call(app_settings, "openPage", QStringLiteral("stacks"));
    QTest::qWait(50);
    QObject* stacks = need_qml_object(app_settings, "SettingsStacksPanel");
    CHECK(stacks->property("loopsKept").toBool());
    auto* sheet = qobject_cast<QQuickItem*>(app_settings);
    const auto loop_toggle = [sheet] { return visible_named(sheet, "stackLoop"); };
    // A new program's stack loops; switched off in its row, it does not.
    REQUIRE(loop_toggle() != nullptr);
    CHECK(loop_toggle()->property("checked").toBool());
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(
                                               seventhslide::test::scrolled_to(loop_toggle())));
    CHECK_FALSE(facade.shown_show().stacks()->stacks().front().toMap()
                    .value(QStringLiteral("loop")).toBool());

    // Exit in the Service panel's toolbar closes the program. Settings stays,
    // and works the library's stacks.
    call(app_settings, "close");
    QTest::qWait(20);
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(visible_named(content, "exitProgramButton")));
    QTest::qWait(20);
    CHECK(facade.openProgramId() == -1);
    CHECK(&facade.shown_show() == &facade.library_show());
    CHECK(visible_named(content, "exitProgramButton") == nullptr);
    REQUIRE(facade.openProgram(id).isEmpty());
    call(app_settings, "openPage", QStringLiteral("stacks"));
    QTest::qWait(20);
    facade.closeProgram();
    QTest::qWait(20);
    CHECK(app_settings->property("open").toBool());
    CHECK_FALSE(stacks->property("loopsKept").toBool());
    call(app_settings, "close");

    // A service opened from Configure Services closes it too.
    REQUIRE(facade.openProgram(id).isEmpty());
    QTest::qWait(20);
    const auto service = facade.library_show().rundown()->serviceId();
    REQUIRE(service > 0);
    QObject* services = need_qml_object(window, "ServicesState");
    call(services, "openService", QVariant::fromValue(service));
    QTest::qWait(20);
    CHECK(&facade.shown_show() == &facade.library_show());
    CHECK(facade.openProgramId() == -1);
    ui.check_no_warnings();
}

TEST_CASE("With a program open, each window edits the show it was opened on, and Settings stays as it closes",
          "[ui][signage][settings]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto program =
        facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    OperatorUi ui(facade);
    QTest::qWait(50);
    auto* content = ui.window()->contentItem();
    const auto name = QString::fromStdString(facade.library_show().session().primary_output()->name);
    const auto shown_by = [](QObject* editor) { return editor->property("show").value<seventhslide::app::ShowConsole*>(); };

    // What the Fonts page names is the library's, whatever show is shown.
    QObject* settings = ui.find_component("AppSettingsDialog");
    call(settings, "openPage", QStringLiteral("fonts"));
    QObject* fonts = need_qml_object(settings, "SettingsFontsState");
    call(fonts, "openUse", QVariantMap{{QStringLiteral("kind"), QStringLiteral("output")},
                                       {QStringLiteral("name"), name}});
    QObject* output = ui.find_component("OutputEditDialog");
    CHECK(output->property("open").toBool());
    CHECK(shown_by(output) == &facade.library_show());

    // The program closes: the library's output is edited on, and Settings
    // keeps what is typed in it.
    QObject* general = need_qml_object(settings, "SettingsGeneralState");
    general->setProperty("organizationName", QStringLiteral("Typed"));
    facade.closeProgram();
    QTest::qWait(20);
    CHECK(output->property("open").toBool());
    CHECK(settings->property("open").toBool());
    CHECK(general->property("organizationName") == QStringLiteral("Typed"));
    call(output, "close");
    call(settings, "close");

    // The Output window on the program's own closes with it, and an output's
    // number pressed is no output of the library's.
    REQUIRE(facade.openProgram(program).isEmpty());
    QTest::qWait(20);
    ui.open_output(QString::fromStdString(facade.shown_show().session().outputs().front().name),
                   QStringLiteral("general"));
    CHECK(shown_by(output) == &facade.shown_show());
    ui.window()->setProperty("armedOutput", 0);

    // Its stacks go by its schedule: no auto-advance to set.
    auto* menu = ui.find_component("ControllerOptionsMenu");
    call(output, "close");
    call(menu, "openAt");
    QTest::qWait(20);
    CHECK(seventhslide::test::visible_text_under(content, QStringLiteral("Follow live line")) != nullptr);
    CHECK(seventhslide::test::visible_text_under(content, QStringLiteral("Auto-advance")) == nullptr);
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    ui.open_output(QString::fromStdString(facade.shown_show().session().outputs().front().name),
                   QStringLiteral("general"));
    facade.closeProgram();
    QTest::qWait(20);
    CHECK_FALSE(output->property("open").toBool());
    CHECK(ui.window()->property("armedOutput").toInt() == -1);
    call(menu, "openAt");
    QTest::qWait(20);
    CHECK(seventhslide::test::visible_text_under(content, QStringLiteral("Auto-advance")) != nullptr);
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    ui.check_no_warnings();
}

TEST_CASE("The theme designer draws the draft of the show it edits", "[ui][signage][themes]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto program =
        facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    auto& show = facade.shown_show();
    const auto output = QString::fromStdString(show.session().outputs().front().name);
    const auto theme = show.themes()->create(output, QStringLiteral("song"), QStringLiteral("Welcome"))
                           .value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(theme.isEmpty());
    OperatorUi ui(facade);
    QTest::qWait(50);
    REQUIRE(facade.slideEdit()->openTheme(show.themes(), output, QStringLiteral("song"), theme));
    QTest::qWait(50);
    (void)ui.find_component("SlideEditorWindow");
    QStringList drafts;
    for (QQuickItem* image : seventhslide::test::visible_items_of(ui.window()->contentItem(), "QQuickImage")) {
        const auto source = image->property("source").toString();
        if (source.startsWith(QStringLiteral("image://themepreview/draft"))) {
            drafts << source;
        }
    }
    REQUIRE(drafts.size() == 1);
    CHECK(drafts.front().contains(QStringLiteral("show=") + show.id()));
    facade.slideEdit()->cancel();
    ui.check_no_warnings();
}

TEST_CASE("A program's service panel is its schedule: each entry says how it plays, its settings are the "
          "toolbar's, and Run is the Controller's in Auto's place",
          "[ui][signage][schedule]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const Library& lib = facade.lib;
    const auto made = facade.programs()->createProgram(QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(made.value(QStringLiteral("id")).toLongLong()).isEmpty());
    auto& show = facade.shown_show();
    REQUIRE(show.schedule() != nullptr);
    REQUIRE(add_song(*show.rundown(), static_cast<qint64>(lib.songs.front())));
    OperatorUi ui(facade);
    QTest::qWait(50);

    QObject* panel = ui.find_component("ServicePanel");
    CHECK(panel->property("scheduleShown").toBool());
    auto* window_item = qobject_cast<QQuickItem*>(panel);
    // The entry's row says how long it plays, and when.
    auto* line = visible_named(window_item, "entryLine");
    REQUIRE(line != nullptr);
    CHECK(line->property("text").toString() == QStringLiteral("8 s a step · Now – Forever"));
    REQUIRE(visible_named(window_item, "entrySettingsButton") != nullptr);
    // Run is the Controller's, in Auto's place.
    QObject* controller = ui.find_component("ControllerColumn");
    auto* run = visible_named(qobject_cast<QQuickItem*>(controller), "runScheduleButton");
    REQUIRE(run != nullptr);

    // Entry Settings on the selected entry: a step of under a second is
    // refused as it is typed.
    const auto entry_id = show.session().service_items().front().item_id.value_or(-1);
    QObject* selection = panel->property("itemSelection").value<QObject*>();
    REQUIRE(selection != nullptr);
    REQUIRE(QMetaObject::invokeMethod(selection, "selectOnly", Q_ARG(QVariant, QVariant::fromValue(entry_id))));
    CHECK(panel->property("canSetEntry").toBool());
    REQUIRE(QMetaObject::invokeMethod(panel, "toolEntrySettings"));
    QObject* settings = ui.find_component("EntrySettingsDialog");
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("draftSeconds").toString() == QStringLiteral("8"));
    settings->setProperty("draftSeconds", QStringLiteral("0"));
    CHECK_FALSE(settings->property("refusal").toString().isEmpty());
    settings->setProperty("draftSeconds", QStringLiteral("12"));
    CHECK(settings->property("refusal").toString().isEmpty());
    // A start typed as Service Settings' date is: today, at nine, until
    // changed; February 30 is no date, and a time left out is asked for. A
    // start gone by, so Run schedule plays it below.
    auto* starts = settings->property("starts").value<QObject*>();
    REQUIRE(starts != nullptr);
    QVariant today;
    REQUIRE(QMetaObject::invokeMethod(settings, "today", Q_RETURN_ARG(QVariant, today)));
    REQUIRE(QMetaObject::invokeMethod(starts, "choose", Q_ARG(QVariant, true), Q_ARG(QVariant, today)));
    CHECK(starts->property("at").toString().endsWith(QStringLiteral("T09:00:00")));
    // Its day, month and year fields show.
    CHECK(visible_named(qobject_cast<QQuickItem*>(settings), "entryStartsD") != nullptr);
    CHECK(visible_named(qobject_cast<QQuickItem*>(settings), "entryStartsY") != nullptr);
    starts->setProperty("day", QStringLiteral("30"));
    starts->setProperty("month", QStringLiteral("02"));
    starts->setProperty("year", QStringLiteral("20"));
    CHECK(starts->property("at").isNull());
    CHECK(settings->property("refusal").toString().contains(QStringLiteral("is not a date")));
    starts->setProperty("day", QStringLiteral("1"));
    starts->setProperty("month", QStringLiteral("12"));
    starts->setProperty("time", QString());
    CHECK(settings->property("refusal").toString().startsWith(QStringLiteral("Say what time it starts")));
    starts->setProperty("time", QStringLiteral("7:30 pm"));
    CHECK(starts->property("at").toString() == QStringLiteral("2020-12-01T19:30:00"));
    CHECK(settings->property("refusal").toString().isEmpty());
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    QTest::qWait(20);
    CHECK(line->property("text").toString().startsWith(QStringLiteral("12 s a step")));
    CHECK(SignageRepository(*facade.open_library().database())
              .list_entries(facade.openProgramId())
              .front()
              .starts_at
          == "2020-12-01T19:30:00");

    // Run: the entry plays at once.
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(run));
    QTest::qWait(20);
    CHECK(show.schedule()->running());
    CHECK(show.session().service_item_index_on(show.session().stack_defs().front().id) == 0);
    REQUIRE(show.schedule()->setRunning(false).isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("Configure Signage checks a machine's updates, says how they are set, and installs the one found",
          "[ui][signage]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    seventhslide::app::SignageMachinesController::Heard lobby;
    lobby.status = {{"name", "Lobby screen"}, {"app", "0.0.1"}};
    lobby.status["update"] = {{"state", "current"}, {"checked", "2026-11-30T09:00:00Z"}};
    // A folder stands in for GitHub.
    const auto release = dir.path / "releases" / "v0.0.2";
    std::filesystem::create_directories(release.parent_path());
    std::ofstream{release} << R"({"tag_name": "v0.0.2", "body": "## New\n\n- A thing\n",
        "html_url": "https://github.com/umpquadigital/seventhslide/releases/tag/v0.0.2"})";
    facade.releaseNotes()->set_base(QUrl::fromLocalFile(QString::fromStdString((dir.path / "releases").string() + "/")));
    lobby.connected = true;
    std::vector<std::string> told;
    seventhslide::app::SignageMachinesController::Network network;
    network.members = [](const std::string& uid) {
        seventhslide::sync::Members list;
        list.library = uid;
        seventhslide::sync::Member m;
        m.machine = "lobby";
        m.key = seventhslide::crypto::SigningKey::generate().public_key();
        m.name = "Lobby screen";
        m.role = seventhslide::sync::Role::Signage;
        list.members.emplace(m.machine, std::move(m));
        return std::optional(std::move(list));
    };
    network.found = [&lobby](const std::string&) {
        return std::map<std::string, seventhslide::app::SignageMachinesController::Heard>{{"lobby", lobby}};
    };
    network.update_now = [&told](const std::string&, const std::string&, const std::string& version) {
        told.push_back("now " + version);
        return std::string();
    };
    network.check_updates = [&told](const std::string&, const std::string&) {
        told.emplace_back("check");
        return std::string();
    };
    network.set_update_settings = [&](const std::string&, const std::string&,
                                      const seventhslide::update::UpdateSettings& settings) {
        told.push_back(settings.to_json().dump());
        // As the machine says once it has them.
        lobby.status["update_settings"] = settings.to_json();
        return std::string();
    };
    facade.signageMachines()->set_network(std::move(network));
    OperatorUi ui(facade);
    QTest::qWait(50);
    QObject* app_settings = ui.find_component("AppSettingsDialog");
    call(app_settings, "openPage", QStringLiteral("signage"));
    QTest::qWait(50);
    auto* sheet = qobject_cast<QQuickItem*>(app_settings);
    QObject* signage = need_qml_object(app_settings, "SettingsSignageState");
    call(signage, "pick", QStringLiteral("lobby"));
    QTest::qWait(20);
    // None of it under the list: in the machine's window, on its second page.
    for (const auto* name : {"machineVersion", "updateHoursChoice"}) {
        CHECK(visible_named(sheet, name) == nullptr);
    }
    call(signage, "edit");
    QTest::qWait(50);
    QObject* window = ui.find_component("MachineEditDialog");
    auto* card = qobject_cast<QQuickItem*>(window);
    CHECK(window->property("page") == QStringLiteral("destinations"));
    CHECK(visible_named(card, "machineUpdatesPage") == nullptr);
    window->setProperty("page", QStringLiteral("updates"));
    QTest::qWait(20);
    CHECK(visible_named(card, "machineDestinationsTable") == nullptr);
    QObject* updates = need_qml_object(window, "MachineUpdatesState");
    const auto version = [&] { return visible_named(card, "machineVersion")->property("text").toString().toStdString(); };
    const auto hint = [&](const char* row) {
        return visible_named(card, row)->property("hint").toString().toStdString();
    };
    const auto press = [&](const char* name) {
        auto* button = visible_named(card, name);
        REQUIRE(button != nullptr);
        seventhslide::test::click(ui.window(), seventhslide::test::centre_of(button));
    };
    const auto enabled = [&](const char* name) { return visible_named(card, name)->isEnabled(); };
    const auto heard = [&](nlohmann::json update) {
        lobby.status["update"] = std::move(update);
        facade.signageMachines()->refresh();
        QTest::qWait(20);
    };
    CHECK(version() == "0.0.1");
    CHECK_THAT(hint("machineCheckRow"), ContainsSubstring("Up to date. Last checked"));
    CHECK(visible_named(card, "machineRelease") == nullptr);
    press("machineCheckButton");
    CHECK(told == std::vector<std::string>{"check"});
    heard({{"state", "current"}, {"checking", true}});
    CHECK(hint("machineCheckRow") == "Checking for updates…");
    CHECK_FALSE(enabled("machineCheckButton"));
    heard({{"state", "unknown"}, {"trouble", "This machine could not reach GitHub."}});
    CHECK(hint("machineCheckRow") == "This machine could not reach GitHub.");
    CHECK(visible_named(card, "machineRelease") == nullptr);

    // A newer release, under the settings, with its notes.
    heard({{"state", "waiting"}, {"version", "0.0.2"}, {"why", "A program is arriving."},
           {"checked", "2026-11-30T09:00:00Z"}});
    REQUIRE(visible_named(card, "machineRelease") != nullptr);
    CHECK_THAT(hint("machineCheckRow"), ContainsSubstring("Last checked"));
    CHECK(visible_named(card, "machineReleaseRow")->property("label") == QStringLiteral("SeventhSlide 0.0.2 is available"));
    CHECK(hint("machineReleaseRow") == "Downloaded. A program is arriving.");
    REQUIRE(seventhslide::test::wait_until(
        [&] { return visible_named(card, "machineReleaseNotes") != nullptr; }, 5000));
    CHECK(facade.releaseNotes()->notes().size() == 2);
    press("machineInstallButton");
    CHECK(told.back() == "now 0.0.2");
    heard({{"state", "installing"}, {"version", "0.0.2"}});
    CHECK(hint("machineReleaseRow") == "Installing…");
    CHECK_FALSE(enabled("machineInstallButton"));
    CHECK_FALSE(enabled("machineCheckButton"));
    heard({{"state", "failed"}, {"version", "0.0.2"}, {"why", "The disk is full."}});
    CHECK(hint("machineReleaseRow") == "The disk is full.");
    CHECK(enabled("machineInstallButton"));
    heard({{"state", "current"}, {"checked", "2026-11-30T09:00:00Z"}});
    CHECK(visible_named(card, "machineRelease") == nullptr);

    // At any time, until given hours; they start in the night.
    CHECK_FALSE(updates->property("hoursSet").toBool());
    CHECK(visible_named(card, "updateHoursFrom") == nullptr);
    call(updates, "chooseHours", true);
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(told.back() == R"({"automatic":true,"hours":{"from":"02:00","to":"05:00"}})");
    REQUIRE(visible_named(card, "updateHoursFrom") != nullptr);
    // What is typed holds while the machine is heard again, and what is no
    // time is not sent.
    const auto sent = told.size();
    call(updates, "typeFrom", QStringLiteral("soon"));
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(updates->property("draftFrom") == QStringLiteral("soon"));
    call(updates, "keepHours");
    CHECK(told.size() == sent);
    call(updates, "typeFrom", QStringLiteral("23:15"));
    call(updates, "keepHours");
    CHECK(told.back() == R"({"automatic":true,"hours":{"from":"23:15","to":"05:00"}})");
    // Left as they are, they are not sent again; and one being typed holds as
    // the machine says it has the other.
    call(updates, "keepHours");
    CHECK(told.size() == sent + 1);
    call(updates, "typeTo", QStringLiteral("6"));
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(updates->property("draftTo") == QStringLiteral("6"));
    CHECK(updates->property("hoursKept") == QStringLiteral("23:15-05:00"));
    call(updates, "resetHours");
    call(updates, "chooseHours", false);
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(told.back() == R"({"automatic":true,"hours":null})");
    CHECK_FALSE(updates->property("hoursSet").toBool());

    // Not by itself: no hours to set.
    press("machineAutoUpdateSwitch");
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(told.back() == R"({"automatic":false,"hours":null})");
    CHECK(visible_named(card, "updateHoursChoice") == nullptr);

    // Its release channel, as it says it has it, and none to set until it
    // does.
    CHECK_FALSE(enabled("machineChannelChoice"));
    heard({{"state", "current"}, {"channel", "beta"}, {"checked", "2026-11-30T09:00:00Z"}});
    auto* channel = visible_named(card, "machineChannelChoice");
    CHECK(channel->property("current").toInt() == 1);
    CHECK(hint("machineChannelRow") == "Betas as well as final releases.");
    REQUIRE(enabled("machineChannelChoice"));
    // Stable, on the left.
    seventhslide::test::click(ui.window(),
                              channel->mapToScene(QPointF(channel->width() / 4, channel->height() / 2)).toPoint());
    CHECK(told.back() == R"({"automatic":false,"channel":"stable","hours":null})");
    heard({{"state", "current"}, {"channel", "stable"}, {"checked", "2026-11-30T09:00:00Z"}});
    CHECK(channel->property("current").toInt() == 0);
    CHECK(hint("machineChannelRow") == "Final releases only.");
    heard({{"state", "downloading"}, {"version", "0.0.2"}, {"channel", "stable"}});
    CHECK_FALSE(enabled("machineChannelChoice"));
    // A build that cannot update itself says so where checks would.
    heard({{"state", "cannot"}, {"why", "This build of SeventhSlide cannot update itself. Update it by hand."},
           {"channel", "stable"}});
    CHECK(hint("machineCheckRow") == "This build of SeventhSlide cannot update itself. Update it by hand.");
    CHECK_FALSE(enabled("machineCheckButton"));
    CHECK(visible_named(card, "machineRelease") == nullptr);

    // One too old to sync with this computer: told to update, and no more.
    lobby.status = {{"app", "0.0.1"}};
    lobby.connected = false;
    lobby.other_protocol = true;
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(version() == "0.0.1");
    CHECK(hint("machineCheckRow") == "Too old to sync with this computer until it has updated.");
    CHECK_FALSE(enabled("machineCheckButton"));
    CHECK_FALSE(enabled("machineAutoUpdateSwitch"));
    CHECK_FALSE(enabled("machineChannelChoice"));
    CHECK(hint("machineChannelRow") == "Set from a computer connected to the machine.");
    CHECK(visible_named(card, "machineReleaseRow")->property("label").toString().contains(
        QString::fromUtf8(seventhslide::version_string())));
    press("machineInstallButton");
    CHECK(told.back() == "now ");
    CHECK(visible_named(card, "updateHoursChoice") == nullptr);
    // One newer: this computer is what is updated.
    lobby.status = {{"app", "99.0.0"}};
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(version() == "99.0.0");
    CHECK(hint("machineCheckRow") == "Update SeventhSlide on this computer to sync with it.");
    CHECK(visible_named(card, "machineRelease") == nullptr);
    // As this one is, and up to date.
    lobby.other_protocol = false;
    lobby.connected = true;
    lobby.status = {{"app", std::string(seventhslide::version_string())}, {"update", {{"state", "current"}}}};
    facade.signageMachines()->refresh();
    QTest::qWait(20);
    CHECK(version() == std::string(seventhslide::version_string()));
    CHECK(hint("machineCheckRow") == "Not checked yet.");
    CHECK(enabled("machineCheckButton"));
    CHECK(visible_named(card, "machineRelease") == nullptr);
    ui.check_no_warnings();
    facade.signageMachines()->set_network({});
}

TEST_CASE("Settings › Signage sets up each machine's destinations once, and Send picks the output each shows",
          "[ui][signage]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const Library& lib = facade.lib;
    SignageRepository repo(*facade.open_library().database());
    // A program showing a song: its first slide is its thumbnail.
    const auto program = facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    REQUIRE(add_song(*facade.shown_show().rundown(), static_cast<qint64>(lib.songs.front())));
    facade.closeProgram();
    const seventhslide::model::SignageMachine lobby{
        .machine_id = "lobby", .name = "Lobby screen",
        .hardware = {.displays = {{"serial:L1", "Lobby TV", 1920, 1080}}, .sound = {{"hdmi-0", "HDMI"}}},
        .reported_at = "2026-11-30T09:00:00Z"};
    REQUIRE(repo.record_machine(lobby));
    facade.signageMachines()->refresh();
    OperatorUi ui(facade);
    QTest::qWait(50);

    // Settings › Signage: the machine, and its destinations.
    QObject* app_settings = ui.find_component("AppSettingsDialog");
    call(app_settings, "openPage", QStringLiteral("signage"));
    QTest::qWait(50);
    auto* sheet = qobject_cast<QQuickItem*>(app_settings);
    auto* machine_list = visible_named(sheet, "machineList");
    REQUIRE(machine_list != nullptr);
    CHECK(machine_list->property("count").toInt() == 1);
    QObject* signage = need_qml_object(app_settings, "SettingsSignageState");
    // The search leaves the machines whose names have its words.
    signage->setProperty("search", QStringLiteral("porch"));
    QTest::qWait(20);
    CHECK(machine_list->property("count").toInt() == 0);
    signage->setProperty("search", QStringLiteral("lobby"));
    QTest::qWait(20);
    CHECK(machine_list->property("count").toInt() == 1);
    // Picked: Edit, and nothing to stop.
    auto* edit = visible_named(sheet, "machineEditButton");
    REQUIRE(edit != nullptr);
    CHECK_FALSE(edit->isEnabled());
    call(signage, "pick", QStringLiteral("lobby"));
    QTest::qWait(20);
    CHECK(edit->isEnabled());
    CHECK_FALSE(visible_named(sheet, "machineStopButton")->isEnabled());
    CHECK(visible_named(sheet, "machineSendChangesButton") == nullptr);

    // Edit: the machine's destinations, in the Output window's table, set
    // against what it has. Live is the Output window's alone.
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(edit));
    QTest::qWait(50);
    QObject* card = ui.find_component("MachineEditDialog");
    REQUIRE(card->property("open").toBool());
    auto* card_item = qobject_cast<QQuickItem*>(card);
    REQUIRE(visible_named(card_item, "machineDestinationsTable") != nullptr);
    QObject* dests = need_qml_object(card, "OutputDestinationsState");
    CHECK(dests->property("destinations").toList().isEmpty());
    call(dests, "addDestination", QStringLiteral("display"));
    QTest::qWait(20);
    const auto table = dests->property("destinations").toList();
    REQUIRE(table.size() == 1);
    const auto screen = table.front().toMap();
    CHECK(screen.value(QStringLiteral("screenLabel")) == QStringLiteral("Lobby TV"));
    CHECK(seventhslide::test::visible_text_under(card_item, QStringLiteral("Lobby TV")) != nullptr);
    CHECK(seventhslide::test::visible_text_under(card_item, QStringLiteral("Ignore Live")) == nullptr);
    CHECK_FALSE(call(dests, "setDestinationScreen", screen.value(QStringLiteral("id")), QStringLiteral("serial:X"))
                    .toBool());
    CHECK(call(dests, "setDestinationSoundDevice", screen.value(QStringLiteral("id")), QStringLiteral("hdmi-0"))
              .toBool());
    CHECK(repo.load_machine_destinations("lobby").front().value("audio_device", std::string()) == "hdmi-0");
    // Its size is a height alone: whichever output drives it gives the shape.
    const auto sizes = call(dests, "destSizeChoices", call(dests, "selectedDestination")).toList();
    REQUIRE(sizes.size() == 8);
    CHECK(sizes[0].toMap().value(QStringLiteral("label")) == QStringLiteral("Match output"));
    CHECK(sizes[1].toMap().value(QStringLiteral("label")) == QStringLiteral("2160p"));
    CHECK(sizes[1].toMap().value(QStringLiteral("note")).toString().isEmpty());
    call(dests, "setDestinationSize", screen.value(QStringLiteral("id")), 720);
    CHECK(repo.load_machine_destinations("lobby").front().value("max_height", 0) == 720);
    CHECK(call(dests, "destSizeChoice", call(dests, "selectedDestination")).toInt() == 720);
    call(card, "close");
    QTest::qWait(20);
    CHECK_FALSE(card->property("open").toBool());

    // Another machine's window lists the sound devices it has, and closes
    // with Settings.
    seventhslide::model::SignageMachine porch = lobby;
    porch.machine_id = "porch";
    porch.name = "Porch screen";
    porch.hardware.sound = {{"usb-1", "USB speakers"}};
    REQUIRE(repo.record_machine(porch));
    facade.signageMachines()->refresh();
    call(card, "edit", QStringLiteral("porch"));
    call(dests, "addDestination", QStringLiteral("display"));
    QTest::qWait(20);
    QStringList sounds;
    for (const auto& device : dests->property("soundDevices").toList()) {
        sounds << device.toMap().value(QStringLiteral("key")).toString();
    }
    CHECK(sounds.contains(QStringLiteral("usb-1")));
    CHECK_FALSE(sounds.contains(QStringLiteral("hdmi-0")));
    call(app_settings, "close");
    CHECK_FALSE(card->property("open").toBool());
    repo.forget_machine("porch");
    facade.signageMachines()->refresh();

    // Configure Programs: the program, with its thumbnail; Send drops down
    // the machines.
    QObject* window = ui.find_component("ServicePickerDialog");
    call(window, "showPage", QStringLiteral("signage"));
    QObject* page = need_qml_object(window, "SignageProgramsPage");
    page->setProperty("selectedId", QVariant::fromValue(program));
    QTest::qWait(20);
    CHECK(page->property("canSend").toBool());
    auto* page_item = qobject_cast<QQuickItem*>(page);
    // Its items under its name; and, sent nowhere, in use on no machine.
    CHECK(seventhslide::test::visible_text_under(page_item, QStringLiteral("1 item")) != nullptr);
    auto* in_use = item_named(page_item, QStringLiteral("programInUse"));
    REQUIRE(in_use != nullptr);
    CHECK_FALSE(in_use->property("checked").toBool());
    // The search leaves the programs it names; one it leaves out is not
    // picked.
    page->setProperty("search", QStringLiteral("porch"));
    CHECK(page->property("shownPrograms").toList().isEmpty());
    CHECK_FALSE(page->property("canOpen").toBool());
    page->setProperty("search", QStringLiteral("lob"));
    CHECK(page->property("canOpen").toBool());
    // Send, by its glyph alone, between Delete and New.
    auto* send_button = visible_named(page_item, "programSendButton");
    REQUIRE(send_button != nullptr);
    CHECK(send_button->property("label").toString().isEmpty());
    CHECK(send_button->x() > visible_named(page_item, "programDeleteButton")->x());
    CHECK(send_button->x() < visible_named(page_item, "programNewButton")->x());
    auto* thumb = item_named(page_item, QStringLiteral("programThumb"));
    REQUIRE(thumb != nullptr);
    CHECK(thumb->property("source").toString().startsWith(QStringLiteral("image://programthumb/")));

    // Send: the machine's screen shows the program's one output, as it was
    // never sent there.
    QObject* send = OperatorUi::component_under(window, "SendProgramDialog");
    REQUIRE(send != nullptr);
    call(send, "openFor", QVariant::fromValue(program), QStringLiteral("Lobby"), QStringLiteral("lobby"));
    QTest::qWait(20);
    CHECK(send->property("open").toBool());
    const auto output = QString::fromStdString(repo.load_outputs(program).front().id);
    const auto dest = screen.value(QStringLiteral("id")).toString();
    CHECK(send->property("routes").toMap().value(dest) == output);
    CHECK(send->property("acceptEnabled").toBool());
    // Each destination by what the table calls it.
    CHECK(seventhslide::test::visible_text_under(qobject_cast<QQuickItem*>(send),
                                                 screen.value(QStringLiteral("name")).toString())
          != nullptr);
    // Nothing picked for it: nothing to send.
    auto* output_field = visible_named(qobject_cast<QQuickItem*>(send), "sendDestinationOutput");
    REQUIRE(output_field != nullptr);
    REQUIRE(QMetaObject::invokeMethod(output_field, "picked", Q_ARG(QVariant, QString())));
    CHECK(send->property("routes").toMap() == QVariantMap{{dest, QString()}});
    CHECK_FALSE(send->property("acceptEnabled").toBool());

    // Sending in place of what another computer sent: said so first, who
    // sent what, and when.
    const auto replaced = [&](QVariantMap sent) {
        return call(send, "replaceText", QVariantMap{{QStringLiteral("sent"), sent}}).toString();
    };
    const auto by_whom = replaced({{QStringLiteral("name"), QStringLiteral("Easter")},
                                   {QStringLiteral("gone"), false},
                                   {QStringLiteral("fromName"), QStringLiteral("Office")},
                                   {QStringLiteral("sentAt"), QStringLiteral("2026-11-30T09:00:00.000Z")}});
    CHECK(by_whom.contains(QStringLiteral("Easter")));
    CHECK(by_whom.contains(QStringLiteral("Office")));
    const auto unknown = replaced({{QStringLiteral("name"), QStringLiteral("Easter")},
                                   {QStringLiteral("gone"), true},
                                   {QStringLiteral("fromName"), QString()},
                                   {QStringLiteral("sentAt"), QStringLiteral("2026-11-30T09:00:00.000Z")}});
    CHECK(unknown.contains(QStringLiteral("another computer")));
    CHECK(unknown.contains(QStringLiteral("since deleted")));
    call(send, "close");

    ui.check_no_warnings();
}

TEST_CASE("With a program open, the Live tab adds device specific live sources, and lists no devices of "
          "this computer",
          "[ui][signage][live]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    auto& live = *facade.liveLibrary();
    live.set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STUDIO (Camera 1)", {}},
                                                            {"device", "USB Camera", {}}};
    });
    live.refresh();
    OperatorUi ui(facade, QStringLiteral("live"));
    QTest::qWait(50);
    QObject* tab = ui.find_component("LiveSourcesTab");
    const auto kinds = [&] {
        QStringList out;
        for (const auto& s : live.sources()) {
            out << s.toMap().value(QStringLiteral("kind")).toString();
        }
        return out;
    };
    const auto choices = [&] {
        QStringList out;
        for (const auto& c : tab->property("createChoices").toList()) {
            out << c.toMap().value(QStringLiteral("id")).toString();
        }
        return out;
    };
    CHECK(kinds() == QStringList{QStringLiteral("ndi"), QStringLiteral("device")});
    CHECK(choices() == QStringList{QStringLiteral("stream")});

    const auto made = facade.programs()->createProgram(QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(made.value(QStringLiteral("id")).toLongLong()).isEmpty());
    QTest::qWait(20);
    CHECK(kinds() == QStringList{QStringLiteral("ndi")});
    CHECK(choices() == QStringList{QStringLiteral("stream"), QStringLiteral("deviceSpecific")});

    // Named in its dialog: listed, and selected.
    call(tab, "createChosen", QStringLiteral("deviceSpecific"));
    QObject* dialog = ui.find_component("DeviceSpecificDialog");
    CHECK(dialog->property("open").toBool());
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("name", QStringLiteral("Stage camera"));
    REQUIRE(dialog->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(dialog, "submit"));
    QTest::qWait(20);
    CHECK(kinds() == QStringList{QStringLiteral("ndi"), QStringLiteral("device_specific")});
    CHECK(tab->property("selectedName") == QStringLiteral("Stage camera"));
    CHECK(tab->property("canDelete").toBool());
    // One by that name is saved already.
    call(tab, "createChosen", QStringLiteral("deviceSpecific"));
    dialog->setProperty("name", QStringLiteral("Stage camera"));
    CHECK(dialog->property("taken").toBool());
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    call(dialog, "close");

    // Not of the library show.
    facade.closeProgram();
    QTest::qWait(20);
    CHECK(kinds() == QStringList{QStringLiteral("ndi"), QStringLiteral("device")});

    // Forgotten.
    REQUIRE(facade.openProgram(made.value(QStringLiteral("id")).toLongLong()).isEmpty());
    QTest::qWait(20);
    CHECK(live.deleteDeviceSpecific(QStringLiteral("Stage camera")).isEmpty());
    CHECK(kinds() == QStringList{QStringLiteral("ndi")});
    CHECK_FALSE(live.deleteDeviceSpecific(QStringLiteral("Stage camera")).isEmpty());
    facade.closeProgram();
    ui.check_no_warnings();
}

TEST_CASE("Services: a deleted service gives way to the one after it, and the last to the one before",
          "[ui][services]")
{
    seventhslide::test::MemoryFacade facade;
    QVariantList ids;
    for (const char* name : {"Advent", "Baptism", "Communion", "Dedication"}) {
        ids.push_back(facade.library()->createService(QString::fromLatin1(name)));
    }
    OperatorUi ui(facade);
    QObject* window = ui.find_component("ServicePickerDialog");
    call(window, "showPage", QStringLiteral("services"));
    QObject* state = need_qml_object(window, "ServicesState");
    call(state, "sortBy", QStringLiteral("name"));

    call(state, "select", ids[2]);
    call(state, "performDelete", ids[2]);
    CHECK(state->property("selectedId").toLongLong() == ids[3].toLongLong());
    call(state, "performDelete", ids[3]);
    CHECK(state->property("selectedId").toLongLong() == ids[1].toLongLong());
    // One that is not picked leaves the pick alone.
    call(state, "performDelete", ids[0]);
    CHECK(state->property("selectedId").toLongLong() == ids[1].toLongLong());
    ui.check_no_warnings();
}
