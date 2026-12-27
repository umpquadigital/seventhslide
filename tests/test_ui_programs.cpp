// Configure Programs' pages, Program Settings, Send, the Service
// panel and Controller with a program open, and Settings › Signage, as the
// operator works them.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "facade_all.hpp"
#include "file_test_helpers.hpp"
#include "glyphs.hpp"
#include "live_library_controller.hpp"
#include "operator_ui.hpp"
#include "release_notes.hpp"
#include "row_values.hpp"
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

#include <string>
#include <utility>

using namespace seventhslide::test::rundown_adds;

using Catch::Matchers::ContainsSubstring;
using seventhslide::db::SignageRepository;
using seventhslide::test::InOwnFolder;
using seventhslide::test::need;
using seventhslide::test::OperatorUi;
using seventhslide::test::call;
using seventhslide::test::date_parts;
using seventhslide::test::need_qml_object;
using seventhslide::test::values_of;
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
    InOwnFolder<BuiltFacade> facade;
    const auto service = facade.library()->createService(QStringLiteral("Vespers"));
    REQUIRE(service > 0);
    OperatorUi ui(facade);
    QObject* window = ui.find_component("ServicePickerDialog");
    const auto say_yes = [window](const char* title) {
        QObject* ask = need(seventhslide::test::dialog_titled(window, QString::fromLatin1(title)));
        REQUIRE(ask->property("open").toBool());
        CHECK(ask->property("acceptLabel").toString() == QStringLiteral("Delete"));
        CHECK(ask->property("danger").toBool());
        call(ask, "submit");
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
}

TEST_CASE("A program is made, named and opened from Configure Programs, and Exit closes it",
          "[ui][signage]")
{
    InOwnFolder<BuiltFacade> facade;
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
    auto* auto_send = need(visible_named(qobject_cast<QQuickItem*>(settings), "programAutoSendSwitch"));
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
    CHECK_FALSE(panel->property("itemStacksShown").toBool());
    CHECK(visible_named(content, "serviceSendButton") == nullptr);
    CHECK(visible_named(content, "stackTargetButton") == nullptr);
    CHECK(visible_named(content, "messageButton") == nullptr);
    const auto side = facade.shown_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(facade.shown_show().stacks()->removeStack(side).isEmpty());
    QTest::qWait(20);

    // The menu beside its name has Configure programs, and nothing of a service's.
    auto* name_menu = need(visible_named(content, "serviceMenuButton"));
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
    // A click on the name goes straight there.
    const auto* name_field = name_menu->parentItem();
    seventhslide::test::click(ui.window(),
                              name_field->mapToScene(QPointF(20, name_field->height() / 2)).toPoint());
    CHECK(window->property("open").toBool());
    CHECK(window->property("page") == QStringLiteral("signage"));
    call(window, "close");
    REQUIRE(seventhslide::test::wait_until([&] { return !window->property("open").toBool(); }, 5000));

    // The Output window's pages, each with a glyph the app has: a program's
    // outputs are previewed here only, and have no Destinations page; the
    // library's have.
    QObject* output = ui.find_component("OutputEditDialog");
    const auto output_pages = [&] {
        ui.open_output(QStringLiteral("Main"), QStringLiteral("general"));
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
        call(output, "close");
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
    QQuickItem* app_settings = ui.open_settings("stacks");
    const auto loop_toggle = [app_settings] { return visible_named(app_settings, "stackLoop"); };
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
    ui.open_settings("stacks");
    facade.closeProgram();
    QTest::qWait(20);
    CHECK(app_settings->property("open").toBool());
    CHECK(loop_toggle() == nullptr);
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
}

TEST_CASE("With a program open, each window edits the show it was opened on, and Settings stays as it closes",
          "[ui][signage][settings]")
{
    InOwnFolder<BuiltFacade> facade;
    const auto program =
        facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    OperatorUi ui(facade);
    QTest::qWait(50);
    auto* content = ui.window()->contentItem();
    const auto shown_by = [](QObject* editor) { return editor->property("show").value<seventhslide::app::ShowConsole*>(); };

    // What the Fonts page names is the library's, whatever show is shown.
    QObject* settings = ui.open_settings("fonts");
    QObject* fonts = need_qml_object(settings, "SettingsFontsState");
    const auto main = seventhslide::test::first_output_id(facade);
    call(fonts, "openUse", QVariantMap{{QStringLiteral("kind"), QStringLiteral("output")},
                                       {QStringLiteral("id"), main}});
    QObject* output = ui.find_component("OutputEditDialog");
    CHECK(output->property("open").toBool());
    CHECK(shown_by(output) == &facade.library_show());
    const auto theme = facade.library_show().themes()->list(main, QStringLiteral("song")).front().toMap();
    call(fonts, "openUse", QVariantMap{{QStringLiteral("kind"), QStringLiteral("theme")},
                                       {QStringLiteral("type"), QStringLiteral("song")},
                                       {QStringLiteral("id"), theme.value(QStringLiteral("id"))},
                                       {QStringLiteral("outputId"), main}});
    CHECK(facade.slideEdit()->active());
    CHECK(facade.designedShow() == &facade.library_show());
    facade.slideEdit()->cancel();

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
    ui.open_output(QStringLiteral("Main"), QStringLiteral("general"));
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
    ui.open_output(QStringLiteral("Main"), QStringLiteral("general"));
    facade.closeProgram();
    QTest::qWait(20);
    CHECK_FALSE(output->property("open").toBool());
    CHECK(ui.window()->property("armedOutput").toInt() == -1);
    call(menu, "openAt");
    QTest::qWait(20);
    CHECK(seventhslide::test::visible_text_under(content, QStringLiteral("Auto-advance")) != nullptr);
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
}

TEST_CASE("The theme designer draws the draft of the show it edits", "[ui][signage][themes]")
{
    InOwnFolder<BuiltFacade> facade;
    const auto program =
        facade.programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    auto& show = facade.shown_show();
    const auto output = seventhslide::test::first_output_id(show);
    const auto theme =
        seventhslide::test::make_theme(*show.themes(), QStringLiteral("song"), QStringLiteral("Welcome"));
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
}

TEST_CASE("A program's service panel is its schedule: each entry says how it plays, its settings are the "
          "toolbar's, and Run is the Controller's in Auto's place",
          "[ui][signage][schedule]")
{
    InOwnFolder<BuiltFacade> facade;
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
    auto* line = need(visible_named(window_item, "entryLine"));
    CHECK(line->property("text").toString() == QStringLiteral("8 s a step · Now – Forever"));
    REQUIRE(visible_named(window_item, "entrySettingsButton") != nullptr);
    // Run is the Controller's, in Auto's place.
    QObject* controller = ui.find_component("ControllerColumn");
    auto* run = need(visible_named(qobject_cast<QQuickItem*>(controller), "runScheduleButton"));

    // Entry Settings on the selected entry: a step of under a second is
    // refused as it is typed.
    const auto entry_id = show.session().service_items().front().item_id.value_or(-1);
    QObject* selection = need(panel->property("itemSelection").value<QObject*>());
    call(selection, "selectOnly", qint64{entry_id});
    CHECK(panel->property("canSetEntry").toBool());
    call(panel, "toolEntrySettings");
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
    auto* starts = need(settings->property("starts").value<QObject*>());
    call(starts, "choose", true, call(settings, "today"));
    CHECK(starts->property("at").toString().endsWith(QStringLiteral("T09:00:00")));
    // Its day, month and year fields show.
    CHECK(visible_named(qobject_cast<QQuickItem*>(settings), "entryStartsD") != nullptr);
    CHECK(visible_named(qobject_cast<QQuickItem*>(settings), "entryStartsY") != nullptr);
    REQUIRE(starts->setProperty("parts", date_parts("30", "02", "20")));
    CHECK(starts->property("at").isNull());
    CHECK(settings->property("refusal").toString().contains(QStringLiteral("is not a date")));
    REQUIRE(starts->setProperty("parts", date_parts("1", "12", "20")));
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
}

TEST_CASE("Configure Signage names a machine, checks its updates, says how they are set, and installs the one found",
          "[ui][signage]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    seventhslide::app::SignageMachinesController::Heard lobby;
    lobby.status = {{"name", "Lobby screen"}, {"app", "0.0.1"}};
    lobby.status["update"] = {{"state", "current"}, {"checked", "2026-11-30T09:00:00Z"}};
    // A folder stands in for GitHub.
    const auto release = dir.path / "releases" / "v0.0.2";
    seventhslide::test::write_file(release, R"({"tag_name": "v0.0.2", "body": "## New\n\n- A thing\n",
        "html_url": "https://github.com/umpquadigital/seventhslide/releases/tag/v0.0.2"})");
    facade.releaseNotes()->set_base(QUrl::fromLocalFile(QString::fromStdString((dir.path / "releases").string() + "/")));
    lobby.connected = true;
    std::string called = "Lobby screen";
    std::vector<std::string> told;
    seventhslide::app::SignageMachinesController::Network network;
    network.members = [&called](const std::string& uid) {
        seventhslide::sync::Members list;
        list.library = uid;
        seventhslide::sync::Member m;
        m.machine = "lobby";
        m.key = seventhslide::crypto::SigningKey::generate().public_key();
        m.name = called;
        m.role = seventhslide::sync::Role::Signage;
        list.members.emplace(m.machine, std::move(m));
        return std::optional(std::move(list));
    };
    network.rename = [&told](const std::string&, const std::string&, const std::string& name) {
        told.push_back("name " + name);
        return std::string();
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
    QQuickItem* app_settings = ui.open_settings("signage");
    QObject* signage = need_qml_object(app_settings, "SettingsSignageState");
    call(signage, "pick", QStringLiteral("lobby"));
    QTest::qWait(20);
    call(signage, "edit");
    QTest::qWait(50);
    QObject* window = ui.find_component("MachineEditDialog");
    auto* card = qobject_cast<QQuickItem*>(window);
    CHECK(window->property("page") == QStringLiteral("general"));
    CHECK(visible_named(card, "machineDestinationsTable") == nullptr);
    QObject* updates = need_qml_object(window, "MachineGeneralState");
    const auto version = [&] { return visible_named(card, "machineVersion")->property("text").toString().toStdString(); };
    const auto hint = [&](const char* row) {
        return visible_named(card, row)->property("hint").toString().toStdString();
    };
    const auto press = [&](const char* name) {
        auto* button = need(visible_named(card, name));
        seventhslide::test::click(ui.window(), seventhslide::test::centre_of(button));
    };
    const auto enabled = [&](const char* name) { return visible_named(card, name)->isEnabled(); };
    const auto hear_again = [&] {
        facade.signageMachines()->refresh();
        QTest::qWait(20);
    };
    const auto heard = [&](nlohmann::json update) {
        lobby.status["update"] = std::move(update);
        hear_again();
    };
    // Its name: typed, told to it as the field is left, and shown so before
    // and after it says it goes by it. Left as it is, it is not told again.
    auto* name = visible_named(card, "machineNameField");
    REQUIRE(name != nullptr);
    CHECK(name->property("text") == QStringLiteral("Lobby screen"));
    press("machineNameField");
    QTest::keyClick(ui.window(), Qt::Key_A, Qt::ControlModifier);
    for (const char key : std::string("Foyer")) {
        QTest::keyClick(ui.window(), key);
    }
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(told == std::vector<std::string>{"name Foyer"});
    CHECK(name->property("text") == QStringLiteral("Foyer"));
    called = "Foyer";
    hear_again();
    CHECK(updates->property("nameTold").toString().isEmpty());
    CHECK(name->property("text") == QStringLiteral("Foyer"));
    call(updates, "setName", QStringLiteral("Foyer "));
    CHECK(told.size() == 1);
    // One it may not go by is refused, and what it goes by stands.
    call(updates, "setName", QString());
    CHECK(told.size() == 1);
    CHECK(name->property("text") == QStringLiteral("Foyer"));
    // One being typed is told to it as the window turns its page, and as it
    // closes, which a refused one puts off.
    seventhslide::test::activate(ui.window());
    seventhslide::test::type_over(name, QStringLiteral("Porch"));
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(need(
                                               seventhslide::test::visible_text_under(card, QStringLiteral("Destinations")))));
    CHECK(window->property("page") == QStringLiteral("destinations"));
    CHECK(told.back() == "name Porch");
    call(window, "edit", QStringLiteral("lobby"));
    seventhslide::test::type_over(name, QString());
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(window->property("open").toBool());
    CHECK(told.size() == 2);
    seventhslide::test::type_over(name, QStringLiteral("Hall"));
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK_FALSE(window->property("open").toBool());
    CHECK(told.back() == "name Hall");
    call(window, "edit", QStringLiteral("lobby"));
    told.clear();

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
    auto* when = need(visible_named(card, "updateHoursChoice"));
    CHECK(when->property("text") == QStringLiteral("At any time"));
    REQUIRE(QMetaObject::invokeMethod(when, "picked", Q_ARG(QVariant, true)));
    hear_again();
    CHECK(when->property("text") == QStringLiteral("Between"));
    CHECK(told.back() == R"({"automatic":true,"hours":{"from":"02:00","to":"05:00"}})");
    REQUIRE(visible_named(card, "updateHoursFrom") != nullptr);
    // What is typed holds while the machine is heard again, and what is no
    // time is not sent.
    const auto sent = told.size();
    REQUIRE(updates->setProperty("typedFrom", QStringLiteral("soon")));
    hear_again();
    CHECK(updates->property("fromText") == QStringLiteral("soon"));
    // Refused as its field is left, which keeps the window open.
    seventhslide::test::activate(ui.window());
    press("updateHoursFrom");
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(window->property("open").toBool());
    CHECK(told.size() == sent);
    REQUIRE(updates->setProperty("typedFrom", QStringLiteral("23:15")));
    call(updates, "keepHours");
    CHECK(told.back() == R"({"automatic":true,"hours":{"from":"23:15","to":"05:00"}})");
    // Left as they are, they are not sent again; and one being typed holds as
    // the machine says it has the other.
    call(updates, "keepHours");
    CHECK(told.size() == sent + 1);
    REQUIRE(updates->setProperty("typedTo", QStringLiteral("6")));
    hear_again();
    CHECK(updates->property("toText") == QStringLiteral("6"));
    CHECK(updates->property("hoursKept") == QStringLiteral("23:15-05:00"));
    call(updates, "resetHours");
    REQUIRE(QMetaObject::invokeMethod(when, "picked", Q_ARG(QVariant, false)));
    hear_again();
    CHECK(told.back() == R"({"automatic":true,"hours":null})");
    CHECK_FALSE(updates->property("hoursSet").toBool());

    // Not by itself: no hours to set.
    press("machineAutoUpdateSwitch");
    hear_again();
    CHECK(told.back() == R"({"automatic":false,"hours":null})");
    CHECK(visible_named(card, "updateHoursChoice") == nullptr);

    // Its release channel, as it says it has it, and none to set until it
    // does.
    CHECK_FALSE(enabled("machineChannelChoice"));
    heard({{"state", "current"}, {"channel", "beta"}, {"checked", "2026-11-30T09:00:00Z"}});
    auto* channel = visible_named(card, "machineChannelChoice");
    CHECK(channel->property("text") == QStringLiteral("Beta"));
    CHECK(hint("machineChannelRow").empty());
    REQUIRE(enabled("machineChannelChoice"));
    REQUIRE(QMetaObject::invokeMethod(channel, "picked", Q_ARG(QVariant, QStringLiteral("stable"))));
    CHECK(told.back() == R"({"automatic":false,"channel":"stable","hours":null})");
    heard({{"state", "current"}, {"channel", "stable"}, {"checked", "2026-11-30T09:00:00Z"}});
    CHECK(channel->property("text") == QStringLiteral("Stable"));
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
    hear_again();
    CHECK(version() == "0.0.1");
    CHECK(hint("machineCheckRow") == "Too old to sync with this computer until it has updated.");
    CHECK_FALSE(enabled("machineCheckButton"));
    CHECK_FALSE(enabled("machineNameField"));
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
    hear_again();
    CHECK(version() == "99.0.0");
    CHECK(hint("machineCheckRow") == "Update SeventhSlide on this computer to sync with it.");
    CHECK(visible_named(card, "machineRelease") == nullptr);
    // As this one is, and up to date.
    lobby.other_protocol = false;
    lobby.connected = true;
    lobby.status = {{"app", std::string(seventhslide::version_string())}, {"update", {{"state", "current"}}}};
    hear_again();
    CHECK(version() == std::string(seventhslide::version_string()));
    CHECK(hint("machineCheckRow") == "Not checked yet.");
    CHECK(enabled("machineCheckButton"));
    CHECK(visible_named(card, "machineRelease") == nullptr);
    facade.signageMachines()->set_network({});
}

TEST_CASE("Settings › Signage sets up each machine's destinations once, and Send picks the output each shows",
          "[ui][signage]")
{
    InOwnFolder<BuiltFacade> facade;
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
    QQuickItem* app_settings = ui.open_settings("signage");
    auto* machine_list = need(visible_named(app_settings, "machineList"));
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
    auto* edit = need(visible_named(app_settings, "machineEditButton"));
    CHECK_FALSE(edit->isEnabled());
    call(signage, "pick", QStringLiteral("lobby"));
    QTest::qWait(20);
    CHECK(edit->isEnabled());
    CHECK_FALSE(visible_named(app_settings, "machineStopButton")->isEnabled());
    CHECK(visible_named(app_settings, "machineSendChangesButton") == nullptr);

    // Edit: the machine's destinations, in the Output window's table, set
    // against what it has. Live is the Output window's alone.
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(edit));
    QTest::qWait(50);
    QObject* card = ui.find_component("MachineEditDialog");
    REQUIRE(card->property("open").toBool());
    auto* card_item = qobject_cast<QQuickItem*>(card);
    card->setProperty("page", QStringLiteral("destinations"));
    QTest::qWait(20);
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
    auto* editor = need(dests->property("editor").value<seventhslide::app::DestinationEditor*>());
    const QString screen_id = screen.value(QStringLiteral("id")).toString();
    CHECK_FALSE(editor->setTarget(screen_id, QStringLiteral("serial:X")).isEmpty());
    CHECK(editor->setSoundDevice(screen_id, QStringLiteral("hdmi-0")).isEmpty());
    CHECK(repo.load_machine_destinations("lobby").front().value("audio_device", std::string()) == "hdmi-0");
    // Its size is a height alone: whichever output drives it gives the shape.
    const auto sizes = call(dests, "destSizeChoices", call(dests, "selectedDestination")).toList();
    REQUIRE(sizes.size() == 8);
    CHECK(sizes[0].toMap().value(QStringLiteral("label")) == QStringLiteral("Match output"));
    CHECK(sizes[1].toMap().value(QStringLiteral("label")) == QStringLiteral("2160p"));
    CHECK(sizes[1].toMap().value(QStringLiteral("note")).toString().isEmpty());
    call(dests, "setDestinationSize", screen_id, 720);
    CHECK(repo.load_machine_destinations("lobby").front().value("max_height", 0) == 720);
    CHECK(call(dests, "destSizeChoice", call(dests, "selectedDestination")).toInt() == 720);
    // A passphrase its stream cannot have keeps the window open, on its page.
    seventhslide::test::activate(ui.window());
    call(dests, "addDestination", QStringLiteral("srt"));
    const auto on_row = [&](const char* label, const char* type) {
        return seventhslide::test::centre_of(
            seventhslide::test::scrolled_to(seventhslide::test::control_on_row(card_item, label, type), 12));
    };
    seventhslide::test::click(ui.window(), on_row("Encryption", "ToggleSwitch"));
    seventhslide::test::click(ui.window(), on_row("Passphrase", "DialogField"));
    seventhslide::test::type_text(ui.window(), QStringLiteral("short"));
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(card->property("open").toBool());
    const QString refusal = QStringLiteral("A passphrase must be 10 to 79 characters long.");
    CHECK(seventhslide::test::visible_text_under(card_item, refusal) != nullptr);
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(need(
                                               seventhslide::test::visible_text_under(card_item, QStringLiteral("General")))));
    CHECK(card->property("page") == QStringLiteral("destinations"));
    // On as it was added, the stream goes off in the list, and on again only with a passphrase.
    const auto stream = [&] { return repo.load_machine_destinations("lobby").back(); };
    const auto switch_in_list = [&] {
        seventhslide::test::click(ui.window(), on_row("SRT 1", "ToggleSwitch"));
    };
    switch_in_list();
    CHECK_FALSE(stream().at("enabled").get<bool>());
    CHECK(seventhslide::test::visible_text_under(card_item, refusal) == nullptr);
    switch_in_list();
    CHECK_FALSE(stream().at("enabled").get<bool>());
    CHECK(seventhslide::test::visible_text_under(card_item, refusal) != nullptr);
    seventhslide::test::click(ui.window(), on_row("Passphrase", "DialogField"));
    seventhslide::test::type_text(ui.window(), QStringLiteral("a long passphrase"));
    switch_in_list();
    CHECK(stream().at("enabled").get<bool>());
    CHECK(stream().at("stream").at("passphrase") == "a long passphrase");
    CHECK(editor->remove(dests->property("selectedDestId").toString()).isEmpty());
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
    // One made elsewhere while the General page shows is on the table once it
    // is turned to.
    CHECK(card->property("page") == QStringLiteral("general"));
    REQUIRE(facade.signageMachines()
                ->destinationEditor()
                ->add(QStringLiteral("porch"), QStringLiteral("display"))
                .contains(QStringLiteral("id")));
    card->setProperty("page", QStringLiteral("destinations"));
    CHECK(dests->property("destinations").toList().size() == 1);
    call(dests, "addDestination", QStringLiteral("display"));
    QTest::qWait(20);
    const QStringList sounds = values_of(dests->property("soundDevices").toList(), "key");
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
    auto* in_use = need(item_named(page_item, QStringLiteral("programInUse")));
    CHECK_FALSE(in_use->property("checked").toBool());
    // The search leaves the programs it names; one it leaves out is not
    // picked.
    page->setProperty("search", QStringLiteral("porch"));
    CHECK(page->property("shownPrograms").toList().isEmpty());
    CHECK_FALSE(page->property("canOpen").toBool());
    page->setProperty("search", QStringLiteral("lob"));
    CHECK(page->property("canOpen").toBool());
    // Send, by its glyph alone, between Delete and New.
    auto* send_button = need(visible_named(page_item, "programSendButton"));
    CHECK(send_button->property("label").toString().isEmpty());
    CHECK(send_button->x() > visible_named(page_item, "programDeleteButton")->x());
    CHECK(send_button->x() < visible_named(page_item, "programNewButton")->x());
    auto* thumb = need(item_named(page_item, QStringLiteral("programThumb")));
    CHECK(thumb->property("source").toString().startsWith(QStringLiteral("image://programthumb/")));

    // Send: the machine's screen shows the program's one output, as it was
    // never sent there.
    QObject* send = need(OperatorUi::component_under(window, "SendProgramDialog"));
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
    auto* output_field = need(visible_named(qobject_cast<QQuickItem*>(send), "sendDestinationOutput"));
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
}

TEST_CASE("With a program open, the Live tab adds device specific live sources, and lists no devices of "
          "this computer",
          "[ui][signage][live]")
{
    InOwnFolder<BuiltFacade> facade;
    auto& live = *facade.liveLibrary();
    live.set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STUDIO (Camera 1)", {}},
                                                            {"device", "USB Camera", {}}};
    });
    live.refresh();
    OperatorUi ui(facade, QStringLiteral("live"));
    QTest::qWait(50);
    QObject* tab = ui.find_component("LiveSourcesTab");
    const auto kinds = [&] { return values_of(live.sources(), "kind"); };
    const auto choices = [&] { return values_of(tab->property("createChoices").toList(), "id"); };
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
    call(dialog, "submit");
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
    CHECK(live.deleteSaved(QStringLiteral("device_specific"), QStringLiteral("Stage camera")).isEmpty());
    CHECK(kinds() == QStringList{QStringLiteral("ndi")});
    CHECK_FALSE(live.deleteSaved(QStringLiteral("device_specific"), QStringLiteral("Stage camera")).isEmpty());
    facade.closeProgram();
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
}
