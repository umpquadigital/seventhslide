// The operator window as the operator works it: it loads, its shortcuts,
// Settings and Service Settings, the output editor, the stacks, Preview
// and takes, and the PIN field.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "rundown_adds.hpp"
#include "slide_edit_session.hpp"
#include "freeform_library_controller.hpp"
#include "glyphs.hpp"
#include "library_controller.hpp"
#include "operator_ui.hpp"
#include "output_settings_controller.hpp"
#include "facade_all.hpp"
#include "stack_controller.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "theme_controller.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/transition.hpp>

#include <functional>

#include <QVariant>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPoint>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QtQml/qqmlextensionplugin.h>

#include <cmath>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

Q_IMPORT_QML_PLUGIN(SeventhSlidePlugin)
Q_IMPORT_QML_PLUGIN(SeventhSlide_NativePlugin)

using seventhslide::test::DiskFacade;
using seventhslide::test::MemoryFacade;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::point_in;
using seventhslide::test::dialog_titled;
using seventhslide::test::drag;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::new_stack;
using seventhslide::test::qml_object;
using seventhslide::test::rundown_row;
using seventhslide::test::type_text;
using seventhslide::test::visible_text_under;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_named;

// A component not registered, or a type that does not resolve, stops the
// whole window from loading.
TEST_CASE("The operator UI loads", "[ui][smoke]")
{
    MemoryFacade facade;

    OperatorUi ui(facade);
    INFO(ui.warnings());
    REQUIRE(ui.window() != nullptr);
    REQUIRE(ui.warnings().empty());
}

TEST_CASE("The dialog on a library that does not open comes back after it was closed", "[ui][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto damaged = seventhslide::library::database_file(dir.path / "libraries" / "default");
    seventhslide::test::write_file(damaged, "no database");
    seventhslide::app::SessionFacade facade;
    REQUIRE_FALSE(facade.init_libraries(dir.path));

    OperatorUi ui(facade);
    QObject* dialog = dialog_titled(ui.window(), QStringLiteral("Could not open the library"));
    REQUIRE(dialog != nullptr);
    CHECK(dialog->property("open").toBool());
    CHECK(dialog->property("blurb").toString() == facade.databaseError());
    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    REQUIRE_FALSE(dialog->property("open").toBool());

    REQUIRE(facade.open_database(dir.path / "good.db"));
    CHECK_FALSE(dialog->property("open").toBool());
    REQUIRE_FALSE(facade.open_database(damaged));
    CHECK(dialog->property("open").toBool());
    // Another opened, there is nothing to say.
    REQUIRE(facade.open_database(dir.path / "good.db"));
    CHECK_FALSE(dialog->property("open").toBool());
    ui.check_no_warnings();
}

TEST_CASE("Of failures close together, each is shown once until they are closed", "[ui]")
{
    MemoryFacade facade;
    OperatorUi ui(facade);
    QObject* dialog = dialog_titled(ui.window(), QStringLiteral("That did not work"));
    REQUIRE(dialog != nullptr);
    const auto fails = [&facade](const char* why) { emit facade.errorOccurred(QString::fromLatin1(why)); };
    const auto shown = [dialog] { return dialog->property("blurb").toString(); };
    fails("The file could not be read.");
    REQUIRE(dialog->property("open").toBool());
    CHECK(shown() == QStringLiteral("The file could not be read."));
    fails("The search failed.");
    fails("The file could not be read.");
    CHECK(shown() == QStringLiteral("The file could not be read.\n\nThe search failed."));

    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    fails("The search failed.");
    CHECK(dialog->property("open").toBool());
    CHECK(shown() == QStringLiteral("The search failed."));
    ui.check_no_warnings();
}

// A library may have no outputs: its last deleted, or one joined from another
// computer before its outputs have come. Nothing is shown, and the window,
// the Settings pages and the song editor still work.
TEST_CASE("The window works with a library that has no outputs", "[ui][smoke][outputs]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Amazing Grace",
                                   .lyrics = "[V1]\nAmazing grace\nHow sweet the sound",
                                   .verse_order = "v1"};
    const auto id = facade.song_repo()->insert(song);
    facade.refresh_library();

    OperatorUi ui(facade);
    REQUIRE(ui.window() != nullptr);
    REQUIRE(facade.library_show().outputSettings()->deleteOutput(QStringLiteral("Main")).isEmpty());
    REQUIRE(facade.library_show().session().outputs().empty());
    QTest::qWait(50);

    // Live, with nowhere to show it.
    facade.library_show().live()->play_song(song);
    QTest::qWait(50);

    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openPage", Q_ARG(QVariant, QStringLiteral("outputs"))));
    QTest::qWait(50);
    REQUIRE(QMetaObject::invokeMethod(settings, "close"));

    QObject* editor = ui.find_component("SongEditDialog");
    REQUIRE(QMetaObject::invokeMethod(editor, "openLibrary",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(id))));
    QTest::qWait(50);
    REQUIRE(QMetaObject::invokeMethod(editor, "close"));

    ui.check_no_warnings();
}

// The operator shortcuts are window shortcuts, which win over the focused
// item's keys. Behind a dialog or editor the keys belong to it (arrows nudge
// the selected object in the Freeform editor and theme designer), so they must
// never move the live output or blank it.
TEST_CASE("Operator shortcuts stand down while a modal is open", "[ui][shortcuts]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);

    using seventhslide::db::MediaKind;
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "a.png", "A");
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "b.png", "B");
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "c.png", "C");
    const auto folder_id = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    for (const char* file : {"a.png", "b.png", "c.png"}) {
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder_id, file);
    }
    facade.refresh_library();
    REQUIRE(facade.library_show().live()->playImageFolder(static_cast<qint64>(folder_id)));
    REQUIRE(facade.library_show().program()->totalLines() == 3);

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(window != nullptr);
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));

    // No modal: the shortcuts drive the live output.
    REQUIRE(facade.library_show().program()->lineCursor() == 0);
    QTest::keyClick(window, Qt::Key_Right);
    REQUIRE(facade.library_show().program()->lineCursor() == 1);
    QTest::keyClick(window, Qt::Key_B);
    REQUIRE(facade.library_show().live()->global_blank());
    QTest::keyClick(window, Qt::Key_B);
    REQUIRE_FALSE(facade.library_show().live()->global_blank());

    QObject* dialog = ui.find_component("AppDialog");
    REQUIRE(dialog->setProperty("open", true));
    QCoreApplication::processEvents();

    for (const auto key : {Qt::Key_Right, Qt::Key_Down, Qt::Key_PageDown, Qt::Key_Left,
                           Qt::Key_Up, Qt::Key_PageUp, Qt::Key_B, Qt::Key_F}) {
        INFO("key " << key);
        QTest::keyClick(window, key);
        REQUIRE(facade.library_show().program()->lineCursor() == 1);
        REQUIRE_FALSE(facade.library_show().live()->global_blank());
        REQUIRE_FALSE(facade.library_show().live()->global_freeze());
    }
    QTest::keyClick(window, Qt::Key_B, Qt::ShiftModifier);
    REQUIRE_FALSE(facade.library_show().session().stack_is_blank(facade.library_show().stacks()->focusedStackId().toStdString()));

    // Closing the modal hands the keys back.
    REQUIRE(dialog->setProperty("open", false));
    QCoreApplication::processEvents();
    QTest::keyClick(window, Qt::Key_Right);
    REQUIRE(facade.library_show().program()->lineCursor() == 2);
    ui.check_no_warnings();
}

// B and F blank and freeze every output; an output's number first, that
// output alone; with Shift, the stack the controller shows. Shift+Esc lifts
// them all.
TEST_CASE("Blank and Freeze keys reach every output, one output, or the stack", "[ui][shortcuts]")
{
    MemoryFacade facade;
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));
    const seventhslide::model::Song song{.lyrics = "---[Verse:1]---\nOne\n[---][---]\nTwo\n",
                                         .verse_order = "v1"};
    facade.library_show().live()->play_song(song);

    const auto& outputs = facade.library_show().session().outputs_on();
    REQUIRE(outputs.size() == 2);
    const std::string first = outputs[0].id;
    const std::string second = outputs[1].id;
    const std::string stack = facade.library_show().stacks()->focusedStackId().toStdString();
    const auto& session = facade.library_show().session();

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(window != nullptr);
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));

    QTest::keyClick(window, Qt::Key_B);
    CHECK(session.output_is_blank(first));
    CHECK(session.output_is_blank(second));
    QTest::keyClick(window, Qt::Key_B);
    CHECK_FALSE(session.output_is_blank(first));
    CHECK_FALSE(session.output_is_blank(second));

    QTest::keyClick(window, Qt::Key_2);
    QTest::keyClick(window, Qt::Key_B);
    CHECK_FALSE(session.output_is_blank(first));
    CHECK(session.output_is_blank(second));
    QTest::keyClick(window, Qt::Key_2);
    QTest::keyClick(window, Qt::Key_F);
    CHECK_FALSE(session.output_is_frozen(first));
    CHECK(session.output_is_frozen(second));

    // No output 9: the number is ignored, and B blanks every output.
    QTest::keyClick(window, Qt::Key_9);
    QTest::keyClick(window, Qt::Key_B);
    CHECK(session.output_is_blank(first));
    CHECK(session.output_is_blank(second));

    // A number waits only a moment for its B or F.
    QTest::keyClick(window, Qt::Key_1);
    CHECK(window->property("armedOutput").toInt() == 0);
    REQUIRE(QTest::qWaitFor([&] { return window->property("armedOutput").toInt() == -1; }, 5000));
    QTest::keyClick(window, Qt::Key_B);
    CHECK_FALSE(session.output_is_blank(first));
    CHECK_FALSE(session.output_is_blank(second));

    QTest::keyClick(window, Qt::Key_B, Qt::ShiftModifier);
    QTest::keyClick(window, Qt::Key_F, Qt::ShiftModifier);
    CHECK(session.stack_is_blank(stack));
    CHECK(session.stack_is_frozen(stack));
    CHECK_FALSE(session.output_is_blank(first));

    QTest::keyClick(window, Qt::Key_Escape, Qt::ShiftModifier);
    CHECK_FALSE(session.stack_is_blank(stack));
    CHECK_FALSE(session.stack_is_frozen(stack));
    CHECK_FALSE(session.output_is_frozen(second));

    ui.check_no_warnings();
}

// Settings' theme priority and its stacks reorder by arrows over their
// tables. These drive them with the mouse, as the operator does, and read the
// result from the session.
TEST_CASE("Settings: the arrows move the picked theme priority up and down", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    QTest::qWait(50);

    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    QQuickItem* up = visible_button_under(sheet, QStringLiteral("priorityMoveUp"));
    QQuickItem* down = visible_button_under(sheet, QStringLiteral("priorityMoveDown"));
    REQUIRE(up != nullptr);
    REQUIRE(down != nullptr);
    QObject* general = need_qml_object(dialog, "SettingsGeneralState");

    // Each tier is named in its row, beside a glyph the app has.
    CHECK(visible_text_under(sheet, QStringLiteral("Item")) != nullptr);
    const QVariantMap icons = general->property("priorityIcons").toMap();
    for (const QString& tier : general->property("priority").toStringList()) {
        INFO("tier: " << tier.toStdString());
        CHECK(seventhslide::app::glyphs::find(icons.value(tier).toString().toStdString())
              != nullptr);
    }

    // None picked: the first is shown picked, and can only go down.
    CHECK_FALSE(up->isEnabled());
    CHECK(down->isEnabled());

    // Send the first to the end, where it can go no further.
    click(ui.window(), centre_of(down));
    click(ui.window(), centre_of(down));
    CHECK_FALSE(down->isEnabled());
    CHECK(up->isEnabled());

    // Pick Global, now in the middle, and move it down one.
    QQuickItem* global = visible_text_under(sheet, QStringLiteral("Global"));
    REQUIRE(global != nullptr);
    click(ui.window(), centre_of(global));
    CHECK(general->property("priority").toStringList()
          == QStringList{QStringLiteral("service"), QStringLiteral("global"),
                         QStringLiteral("content")});
    click(ui.window(), centre_of(down));

    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    const auto order = facade.getAppSettings().value(QStringLiteral("themePriority")).toStringList();
    CHECK(order == QStringList{QStringLiteral("service"), QStringLiteral("content"),
                               QStringLiteral("global")});
    ui.check_no_warnings();
}

TEST_CASE("Settings: whether Blank hides background themes is chosen on the General page",
          "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    QObject* toggle = nullptr;
    REQUIRE(seventhslide::test::wait_until([&] {
        toggle = dialog->findChild<QObject*>(QStringLiteral("settingsBlankBackgrounds"));
        return toggle != nullptr;
    }));
    const auto kept = [&facade] {
        return facade.getAppSettings().value(QStringLiteral("blankBackgrounds")).toBool();
    };

    REQUIRE_FALSE(toggle->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
    CHECK(toggle->property("checked").toBool());
    CHECK_FALSE(kept());
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(kept());
    ui.check_no_warnings();
}

TEST_CASE("Settings: whether videos play when sent live is chosen on the General page",
          "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    QObject* toggle = nullptr;
    REQUIRE(seventhslide::test::wait_until([&] {
        toggle = dialog->findChild<QObject*>(QStringLiteral("settingsAutoplayVideos"));
        return toggle != nullptr;
    }));
    const auto kept = [&facade] {
        return facade.getAppSettings().value(QStringLiteral("autoplayVideos")).toBool();
    };

    REQUIRE(toggle->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
    CHECK_FALSE(toggle->property("checked").toBool());
    CHECK(kept());
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK_FALSE(kept());
    ui.check_no_warnings();
}

TEST_CASE("Settings: where Listen plays is picked on the General page and saved with it",
          "[ui][settings][audio]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    // A device picked before, not plugged in now (no test lists devices).
    REQUIRE(facade.updateAppSettings({{QStringLiteral("listenDevice"), QStringLiteral("usb-headset")}})
                .isEmpty());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    const auto field = [&] {
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        QQuickItem* found = nullptr;
        REQUIRE(seventhslide::test::wait_until([&] {
            found = dialog->findChild<QQuickItem*>(QStringLiteral("listenDevice"));
            return found != nullptr && found->isVisible();
        }));
        return found;
    };

    // Shown as picked, said to be away.
    QQuickItem* listen = field();
    CHECK(listen->property("text").toString() == QStringLiteral("usb-headset (not connected)"));
    QStringList labels;
    for (const QVariant& option : listen->property("options").toList()) {
        labels.append(option.toMap().value(QStringLiteral("label")).toString());
    }
    CHECK(labels == QStringList{QStringLiteral("System default"),
                                QStringLiteral("usb-headset (not connected)"),
                                QStringLiteral("Off")});

    // Off, saved with the dialog: the device stays picked for when it is on.
    REQUIRE(QMetaObject::invokeMethod(listen, "picked", Q_ARG(QVariant, QVariant(false))));
    CHECK(listen->property("text").toString() == QStringLiteral("Off"));
    CHECK_FALSE(facade.getAppSettings().value(QStringLiteral("listenOff")).toBool());
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(facade.getAppSettings().value(QStringLiteral("listenOff")).toBool());
    CHECK(facade.getAppSettings().value(QStringLiteral("listenDevice")).toString()
          == QStringLiteral("usb-headset"));

    // Opened again it reads Off; the system's default, saved, turns it on.
    listen = field();
    CHECK(listen->property("text").toString() == QStringLiteral("Off"));
    REQUIRE(QMetaObject::invokeMethod(listen, "picked", Q_ARG(QVariant, QVariant(QStringLiteral("")))));
    CHECK(listen->property("text").toString() == QStringLiteral("System default"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK_FALSE(facade.getAppSettings().value(QStringLiteral("listenOff")).toBool());
    CHECK(facade.getAppSettings().value(QStringLiteral("listenDevice")).toString().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("Settings: the arrows move the picked stack up and down", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto names = [&facade] {
        QStringList out;
        for (const QVariant& s : facade.library_show().stacks()->stacks()) {
            out.push_back(s.toMap().value(QStringLiteral("name")).toString());
        }
        return out;
    };
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lower thirds")).isEmpty());
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Logos")).isEmpty());
    // Core lists stacks back to front; the panel lists them front to back.
    const QStringList before = names();
    REQUIRE(before.size() == 3);

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    REQUIRE(dialog->setProperty("tab", QStringLiteral("stacks")));
    QTest::qWait(50);

    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    QQuickItem* up = visible_button_under(sheet, QStringLiteral("stackMoveUp"));
    QQuickItem* down = visible_button_under(sheet, QStringLiteral("stackMoveDown"));
    REQUIRE(up != nullptr);
    REQUIRE(down != nullptr);
    // None picked: the front one is shown picked, and can only go back.
    CHECK_FALSE(up->isEnabled());
    CHECK(down->isEnabled());

    // Pick the middle row (in the sheet: the main window shows stack names
    // too) and send it to the back, where it can go no further.
    QQuickItem* middle = visible_text_under(sheet, before.at(1));
    REQUIRE(middle != nullptr);
    click(ui.window(), centre_of(middle));
    click(ui.window(), centre_of(down));
    QStringList expected = before;
    expected.move(1, 0);
    CHECK(names() == expected);
    CHECK_FALSE(down->isEnabled());

    // Then all the way to the front.
    click(ui.window(), centre_of(up));
    click(ui.window(), centre_of(up));
    expected.move(0, 2);
    CHECK(names() == expected);
    CHECK_FALSE(up->isEnabled());
    CHECK(down->isEnabled());
    ui.check_no_warnings();
}

TEST_CASE("Settings: a stack's Preview is switched in its row, and asks before dropping a cue",
          "[ui][settings][preview]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto main = facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id"))
                          .toString().toStdString();
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    REQUIRE(dialog->setProperty("tab", QStringLiteral("stacks")));
    QTest::qWait(50);

    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    const auto toggle = [sheet] { return visible_named(sheet, QStringLiteral("stackPreview")); };
    REQUIRE(toggle() != nullptr);
    CHECK_FALSE(toggle()->property("checked").toBool());
    click(ui.window(), centre_of(seventhslide::test::scrolled_to(toggle())));
    CHECK(facade.library_show().session().preview_stack_ids().contains(main));
    REQUIRE(toggle() != nullptr);
    CHECK(toggle()->property("checked").toBool());

    // Nothing cued: off at once.
    click(ui.window(), centre_of(seventhslide::test::scrolled_to(toggle())));
    CHECK(facade.library_show().session().preview_stack_ids().empty());
    click(ui.window(), centre_of(seventhslide::test::scrolled_to(toggle())));
    REQUIRE(facade.library_show().session().preview_stack_ids().contains(main));

    // Something cued: asked first, and nothing goes until the operator says
    // so.
    const seventhslide::model::Song song{.title = "Be Thou My Vision",
                                         .lyrics = "[V1]\nBe thou my vision", .verse_order = "v1"};
    facade.library_show().session().play_song(song, main);
    REQUIRE(facade.library_show().stacks()->previewCued(QString::fromStdString(main)));
    click(ui.window(), centre_of(seventhslide::test::scrolled_to(toggle())));
    QObject* confirm = dialog_titled(dialog, QStringLiteral("Turn Preview off"));
    REQUIRE(confirm != nullptr);
    CHECK(confirm->property("open").toBool());
    CHECK(facade.library_show().session().preview_stack_ids().contains(main));
    REQUIRE(QMetaObject::invokeMethod(confirm, "submit"));
    CHECK(facade.library_show().session().preview_stack_ids().empty());
    ui.check_no_warnings();
}

TEST_CASE("Settings deletes an output, a stack or a profile once asked", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto& stacks = *facade.library_show().stacks();
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Lobby"))
                .contains(QStringLiteral("name")));
    REQUIRE(stacks.addStack(QStringLiteral("Lower thirds")).isEmpty());
    REQUIRE(facade.profiles()->createProfile(QStringLiteral("Evening")).isEmpty());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    const auto say_yes = [dialog](const char* title) {
        QObject* ask = dialog_titled(dialog, QString::fromLatin1(title));
        REQUIRE(ask != nullptr);
        REQUIRE(ask->property("open").toBool());
        CHECK(ask->property("acceptLabel").toString() == QStringLiteral("Delete"));
        CHECK(ask->property("danger").toBool());
        REQUIRE(QMetaObject::invokeMethod(ask, "submit"));
        CHECK_FALSE(ask->property("open").toBool());
    };

    QObject* outputs = need_qml_object(dialog, "SettingsOutputsState");
    const QStringList ids = outputs->property("ids").toStringList();
    REQUIRE(ids.size() == 2);
    REQUIRE(outputs->setProperty("selectedId", ids.back()));
    call(outputs, "beginDeleteOutput");
    CHECK(outputs->property("ids").toStringList() == ids);
    say_yes("Delete output");
    CHECK(outputs->property("ids").toStringList() == QStringList{ids.front()});

    call(need_qml_object(dialog, "SettingsStacksState"), "beginDeleteStack",
         stacks.stacks().back().toMap().value(QStringLiteral("id")));
    CHECK(stacks.stacks().size() == 2);
    say_yes("Delete stack");
    REQUIRE(stacks.stacks().size() == 1);
    CHECK(stacks.stacks().front().toMap().value(QStringLiteral("name")) != QStringLiteral("Lower thirds"));

    const auto profiles = [&facade] { return facade.profiles()->styleProfiles(); };
    REQUIRE(profiles().size() == 2);
    QObject* library = need_qml_object(dialog, "SettingsLibraryState");
    call(library, "chooseProfile", profiles().back().toMap().value(QStringLiteral("id")));
    call(library, "beginDeleteProfile");
    CHECK(profiles().size() == 2);
    say_yes("Delete profile");
    REQUIRE(profiles().size() == 1);
    CHECK(profiles().front().toMap().value(QStringLiteral("name")) != QStringLiteral("Evening"));
    ui.check_no_warnings();
}

// A click outside, Escape or Cancel closes a window at once when nothing is
// unsaved, and asks first when something is: in the song editor, Settings,
// Service Settings and the output editor, as in the slide editor.
TEST_CASE("Closing an editor with unsaved changes asks first", "[ui][song-edit][settings][output-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Amazing Grace",
                                   .lyrics = "---[Verse:1]---\nAmazing grace\nHow sweet the sound",
                                   .verse_order = "v1"};
    const auto song_id = facade.song_repo()->insert(song);
    const qint64 service_id = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service_id > 0);
    OperatorUi ui(facade);

    const auto invoke = [](QObject* o, const char* method, const QVariant& arg = {}) {
        if (arg.isValid()) {
            REQUIRE(QMetaObject::invokeMethod(o, method, Q_ARG(QVariant, arg)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(o, method));
        }
        QTest::qWait(20);
    };
    const auto is_open = [](QObject* o) { return o->property("open").toBool(); };
    /// ``window``'s own child of QML type ``type`` (its click-away scrim, its
    /// shell), not one of a dialog's inside it.
    const auto own = [](QObject* window, const char* type) -> QObject* {
        for (QObject* child : window->children()) {
            if (QByteArray(child->metaObject()->className()).startsWith(type)) {
                return child;
            }
        }
        return nullptr;
    };
    /// Open, cancel unchanged (closes); open, change, then each way of
    /// closing (Escape, a click outside, Cancel) asks; the confirm's Discard
    /// closes.
    const auto check = [&](QObject* window, const char* confirm_name,
                           const std::function<void()>& open, const std::function<void()>& change) {
        QObject* confirm = window->findChild<QObject*>(QString::fromLatin1(confirm_name));
        REQUIRE(confirm != nullptr);
        QObject* scrim = own(window, "ModalScrim_QMLTYPE_");
        QObject* shell = own(window, "WindowShell_QMLTYPE_");
        REQUIRE(scrim != nullptr);
        REQUIRE(shell != nullptr);
        open();
        REQUIRE(is_open(window));
        invoke(window, "requestCancel");
        CHECK_FALSE(is_open(window));
        CHECK_FALSE(is_open(confirm));

        open();
        change();
        const std::vector<std::pair<const char*, std::function<void()>>> ways{
            {"Escape", [&] { QTest::keyClick(ui.window(), Qt::Key_Escape); }},
            {"a click outside", [&] { REQUIRE(QMetaObject::invokeMethod(scrim, "clicked")); }},
            {"Cancel", [&] { REQUIRE(QMetaObject::invokeMethod(shell, "canceled")); }},
        };
        for (const auto& [way, close] : ways) {
            INFO(way);
            close();
            QTest::qWait(20);
            CHECK(is_open(window));
            CHECK(is_open(confirm));
            invoke(confirm, "close");
        }
        invoke(window, "requestCancel");
        REQUIRE(is_open(confirm));
        invoke(confirm, "submit");
        CHECK_FALSE(is_open(window));
    };

    SECTION("the song editor")
    {
        QObject* dialog = ui.find_component("SongEditDialog");
        QObject* state = need_qml_object(dialog, "SongEditState");
        check(
            dialog, "songDiscardConfirm",
            [&] { invoke(dialog, "openLibrary", QVariant::fromValue<qint64>(song_id)); },
            [&] { REQUIRE(state->setProperty("titleText", QStringLiteral("Amazing Grace (2)"))); });
        // Discarded: the song is as it was.
        CHECK(facade.library()->getSong(song_id).value(QStringLiteral("title")).toString()
              == QStringLiteral("Amazing Grace"));
    }

    SECTION("Settings")
    {
        QObject* dialog = ui.find_component("AppSettingsDialog");
        QObject* general = need_qml_object(dialog, "SettingsGeneralState");
        check(
            dialog, "settingsDiscardConfirm", [&] { invoke(dialog, "openDialog"); },
            [&] { REQUIRE(general->setProperty("organizationName", QStringLiteral("St Mark's"))); });
    }

    SECTION("Service Settings")
    {
        QObject* dialog = ui.find_component("ServiceSettingsDialog");
        QObject* general = need_qml_object(dialog, "ServiceGeneralState");
        check(
            dialog, "serviceDiscardConfirm",
            [&] {
                REQUIRE(QMetaObject::invokeMethod(dialog, "openFor",
                                                  Q_ARG(QVariant, QVariant::fromValue<qint64>(service_id)),
                                                  Q_ARG(QVariant, false)));
                QTest::qWait(20);
            },
            [&] { REQUIRE(general->setProperty("draftName", QStringLiteral("Sunday Evening"))); });
    }

    SECTION("the output editor")
    {
        QObject* dialog = ui.find_component("OutputEditDialog");
        QObject* state = need_qml_object(dialog, "OutputEditState");
        const auto width = [&facade] {
            return facade.library_show().outputSettings()->getOutputSettings(QStringLiteral("Main"))
                .value(QStringLiteral("canvasWidth")).toInt();
        };
        const int width_before = width();
        REQUIRE(width_before > 0);
        const QString changed = QString::number(width_before + 2);
        const auto open = [&] {
            (void)ui.open_output(QStringLiteral("Main"), QStringLiteral("general"));
            QTest::qWait(20);
        };
        check(dialog, "outputDiscardConfirm", open,
              [&] { REQUIRE(state->setProperty("canvasW", changed)); });

        // A change to General is kept to ask about from another page, whose
        // lone Close is the shell's Cancel.
        open();
        REQUIRE(state->setProperty("canvasW", changed));
        invoke(state, "switchTab", QStringLiteral("destinations"));
        QObject* confirm = dialog->findChild<QObject*>(QStringLiteral("outputDiscardConfirm"));
        REQUIRE(confirm != nullptr);
        QObject* shell = own(dialog, "WindowShell_QMLTYPE_");
        REQUIRE(shell != nullptr);
        CHECK(shell->property("closeOnly").toBool());
        REQUIRE(QMetaObject::invokeMethod(shell, "canceled"));
        QTest::qWait(20);
        CHECK(is_open(dialog));
        CHECK(is_open(confirm));
        invoke(confirm, "submit");
        CHECK_FALSE(is_open(dialog));
        // Discarded: the output is as it was.
        CHECK(width() == width_before);
    }
    ui.check_no_warnings();
}

// A theme picked, or the picker cancelled, hands the keys back to the window
// it was opened over: Escape then closes Service Settings.
TEST_CASE("Escape closes Service Settings after its theme picker closes", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const qint64 service_id = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service_id > 0);
    OperatorUi ui(facade);
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));

    QObject* dialog = ui.find_component("ServiceSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openFor",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(service_id)),
                                      Q_ARG(QVariant, false)));
    QTest::qWait(20);
    REQUIRE(dialog->property("open").toBool());
    QObject* picker = need_qml_object(dialog, "ThemePickerDialog");

    for (const char* way : {"Escape", "Cancel"}) {
        INFO(way);
        REQUIRE(QMetaObject::invokeMethod(picker, "openFor", Q_ARG(QVariant, QStringLiteral("Main")),
                                          Q_ARG(QVariant, QStringLiteral("song")),
                                          Q_ARG(QVariant, QString())));
        QTest::qWait(20);
        REQUIRE(picker->property("open").toBool());
        if (QByteArray(way) == "Escape") {
            QTest::keyClick(ui.window(), Qt::Key_Escape);
        } else {
            REQUIRE(QMetaObject::invokeMethod(picker, "cancel"));
        }
        QTest::qWait(20);
        CHECK_FALSE(picker->property("open").toBool());
        CHECK(dialog->property("open").toBool());
    }

    QTest::keyClick(ui.window(), Qt::Key_Escape);
    QTest::qWait(20);
    CHECK_FALSE(dialog->property("open").toBool());
    ui.check_no_warnings();
}

// A window opens holding the keys itself, not on the field it held when it
// last closed, so Escape closes it at once.
TEST_CASE("A window reopens with the keys on itself", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const qint64 service_id = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service_id > 0);
    OperatorUi ui(facade);
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));

    auto* dialog = qobject_cast<QQuickItem*>(ui.find_component("ServiceSettingsDialog"));
    REQUIRE(dialog != nullptr);
    const auto open = [&] {
        REQUIRE(QMetaObject::invokeMethod(dialog, "openFor",
                                          Q_ARG(QVariant, QVariant::fromValue<qint64>(service_id)),
                                          Q_ARG(QVariant, false)));
        QTest::qWait(20);
        REQUIRE(dialog->property("open").toBool());
    };
    open();
    CHECK(ui.window()->activeFocusItem() == dialog);
    QQuickItem* typing = nullptr;
    for (auto* item : dialog->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickTextInput") && item->isVisible()) {
            typing = item;
            break;
        }
    }
    REQUIRE(typing != nullptr);
    typing->forceActiveFocus();
    REQUIRE(typing->hasActiveFocus());
    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    QTest::qWait(20);
    REQUIRE_FALSE(dialog->property("open").toBool());

    open();
    CHECK(ui.window()->activeFocusItem() == dialog);
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    QTest::qWait(20);
    CHECK_FALSE(dialog->property("open").toBool());
    ui.check_no_warnings();
}

// The theme pages' bar: Edit Design, Duplicate and Delete act on the theme
// selected, and wait for one.
TEST_CASE("The output editor's theme bar acts on the selected theme", "[ui][output-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto count = [&facade] {
        return facade.library_show().themes()->list(QStringLiteral("Main"), QStringLiteral("song")).size();
    };
    const auto before = count();
    REQUIRE(before > 0);
    const QString theme = facade.library_show().themes()->list(QStringLiteral("Main"), QStringLiteral("song"))
                              .front().toMap().value(QStringLiteral("id")).toString();

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("OutputEditDialog");
    QObject* state = need_qml_object(dialog, "OutputEditState");
    ui.open_output(QStringLiteral("Main"), QStringLiteral("song"));
    QTest::qWait(50);
    auto* gallery = qobject_cast<QQuickItem*>(qml_object(dialog, "OutputThemeGallery"));
    REQUIRE(gallery != nullptr);
    const auto button = [gallery](const QString& name) {
        QQuickItem* found = visible_button_under(gallery, name);
        INFO("button " << name.toStdString());
        REQUIRE(found != nullptr);
        return found;
    };
    QQuickItem* edit = button(QStringLiteral("themeEditDesign"));
    QQuickItem* duplicate = button(QStringLiteral("themeDuplicate"));
    QQuickItem* remove = button(QStringLiteral("themeDelete"));

    // Nothing selected: nothing to act on.
    REQUIRE(state->setProperty("selectedId", QString()));
    QTest::qWait(20);
    CHECK_FALSE(edit->isEnabled());
    CHECK_FALSE(duplicate->isEnabled());
    CHECK_FALSE(remove->isEnabled());

    REQUIRE(state->setProperty("selectedId", theme));
    QTest::qWait(20);
    click(ui.window(), centre_of(duplicate));
    CHECK(count() == before + 1);

    REQUIRE(state->setProperty("selectedId", theme));
    QTest::qWait(20);
    click(ui.window(), centre_of(remove));
    QObject* confirm = dialog_titled(dialog, QStringLiteral("Delete theme"));
    REQUIRE(confirm != nullptr);
    CHECK(confirm->property("open").toBool());
    REQUIRE(confirm->setProperty("open", false));

    click(ui.window(), centre_of(edit));
    CHECK(facade.slideEdit()->active());
    CHECK(facade.slideEdit()->property("mode").toString() == QStringLiteral("text"));
    ui.check_no_warnings();
}

// Output cards reorder by dragging their title bar.
TEST_CASE("Dragging an output card reorders the outputs", "[ui][drag]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto created = facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage"));
    REQUIRE(created.value(QStringLiteral("error")).toString().isEmpty());
    const auto names = [&facade] {
        QStringList out;
        for (const auto& o : facade.library_show().session().outputs()) {
            out.push_back(QString::fromStdString(o.name));
        }
        return out;
    };
    const QStringList before = names();
    REQUIRE(before.size() == 2);

    OperatorUi ui(facade);
    auto* column = qobject_cast<QQuickItem*>(ui.find_component("OutputsPanel"));
    REQUIRE(column != nullptr);
    QTest::qWait(50);
    QQuickItem* first = visible_text_under(column, before[0]);
    QQuickItem* second = visible_text_under(column, before[1]);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    // A name with marks in it is shown as it is written.
    CHECK(first->property("textFormat").toInt() == Qt::PlainText);
    // Down past the middle of the second card: the first goes after it.
    drag(ui.window(), centre_of(first), centre_of(second) + QPoint(0, 120));
    CHECK(names() == (QStringList{before[1], before[0]}));
    ui.check_no_warnings();
}

// A preview has the shape of what it shows: a portrait output's card and the
// slide thumbnails for it are not a narrow strip in a 16:9 box.
TEST_CASE("Previews take their output's shape", "[ui][outputs]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto created = facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage"));
    REQUIRE(created.value(QStringLiteral("error")).toString().isEmpty());
    auto outputs = facade.library_show().session().outputs();
    REQUIRE(outputs.size() == 2);
    // The first is the primary: the one the slide thumbnails are drawn for.
    outputs[0].canvas_width = 1080;
    outputs[0].canvas_height = 1920;
    outputs[1].canvas_width = 1920;
    outputs[1].canvas_height = 1080;
    facade.set_outputs(outputs);
    const auto aspect_of = [&facade](const QString& id) {
        for (const auto& oc : facade.library_show().session().outputs()) {
            if (QString::fromStdString(oc.id) == id) {
                return static_cast<double>(oc.canvas_width) / oc.canvas_height;
            }
        }
        return 0.0;
    };

    OperatorUi ui(facade);
    auto* column = qobject_cast<QQuickItem*>(ui.find_component("OutputsPanel"));
    REQUIRE(column != nullptr);
    QTest::qWait(50);
    const auto previews =
        seventhslide::test::visible_items_of(column, "seventhslide::app::OutputPreviewItem");
    REQUIRE(previews.size() == 2);
    for (QQuickItem* preview : previews) {
        const auto id = preview->property("outputId").toString();
        INFO("output " << id.toStdString() << ": " << preview->width() << " x " << preview->height());
        REQUIRE(preview->height() > 0);
        CHECK(std::abs(preview->width() / preview->height() - aspect_of(id)) < 0.02);
        // No taller than the card is wide.
        CHECK(preview->height() <= preview->parentItem()->width() + 0.5);
    }

    // The slide gallery's cells, in the primary output's shape.
    QObject* gallery = nullptr;
    for (QObject* o : ui.find_component("ControllerColumn")->findChildren<QObject*>()) {
        if (o->property("slideAspect").isValid() && o->property("thumbH").isValid()) {
            gallery = o;
        }
    }
    REQUIRE(gallery != nullptr);
    const double thumb_w = gallery->property("thumbW").toDouble();
    const double thumb_h = gallery->property("thumbH").toDouble();
    REQUIRE(thumb_h > 0);
    CHECK(std::abs(thumb_w / thumb_h - 1080.0 / 1920.0) < 0.05);
    ui.check_no_warnings();
}

// The toolbar's Send to menu (StackSendMenu): the type default, then every
// stack; picking one arms it, and picking it again lets it go.
TEST_CASE("The Send to menu lists every stack and arms the one picked", "[ui][stacks]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby")).isEmpty());
    QString lobby_id;
    for (const auto& stack : facade.library_show().session().stack_defs()) {
        if (stack.name == "Lobby") {
            lobby_id = QString::fromStdString(stack.id);
        }
    }
    REQUIRE_FALSE(lobby_id.isEmpty());

    OperatorUi ui(facade);
    auto* w = ui.window();
    auto* target = qobject_cast<QQuickItem*>(ui.find_component("StackTargetButton"));
    REQUIRE(target != nullptr);
    REQUIRE(target->isVisible());
    // A row of the open menu (in the popup overlay), not the stack strip's.
    const auto menu_row = [w](const QString& text) -> QQuickItem* {
        for (QQuickItem* item : w->contentItem()->findChildren<QQuickItem*>()) {
            if (item->inherits("QQuickOverlay")) {
                return seventhslide::test::visible_text_under(item, text);
            }
        }
        return nullptr;
    };

    click(w, centre_of(target));
    QTest::qWait(20);
    REQUIRE(menu_row(QStringLiteral("Send to")) != nullptr);
    CHECK(menu_row(QStringLiteral("Type default")) != nullptr);
    QQuickItem* lobby = menu_row(QStringLiteral("Lobby"));
    REQUIRE(lobby != nullptr);
    click(w, centre_of(lobby));
    QTest::qWait(20);
    CHECK(facade.library_show().stacks()->armedSendToId() == lobby_id);
    CHECK(menu_row(QStringLiteral("Send to")) == nullptr);  // it closed

    click(w, centre_of(target));
    QTest::qWait(20);
    lobby = menu_row(QStringLiteral("Lobby"));
    REQUIRE(lobby != nullptr);
    click(w, centre_of(lobby));
    QTest::qWait(20);
    CHECK(facade.library_show().stacks()->armedSendToId().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("The controller's message button sends the stage message and takes it down", "[ui][message]")
{
    MemoryFacade facade;
    auto* live = facade.library_show().live();
    OperatorUi ui(facade);
    auto* w = ui.window();
    auto* button = w->findChild<QQuickItem*>(QStringLiteral("messageButton"));
    REQUIRE(button != nullptr);
    REQUIRE(button->isVisible());
    auto* menu = w->findChild<QObject*>(QStringLiteral("messageMenu"));
    REQUIRE(menu != nullptr);
    const auto open = [&] { return menu->property("visible").toBool(); };
    const auto field_text = [&] {
        return menu->findChild<QObject*>(QStringLiteral("messageField"))->property("text").toString();
    };
    const auto press = [&](const char* name) {
        click(w, centre_of(menu->findChild<QQuickItem*>(QString::fromLatin1(name))));
    };
    const auto open_menu = [&] {
        click(w, centre_of(button));
        REQUIRE(seventhslide::test::wait_until(open));
    };
    const auto wait_closed = [&] {
        REQUIRE(seventhslide::test::wait_until([&] { return !open(); }));
    };
    const auto blank_or_frozen = [&] { return live->global_blank() || live->global_freeze(); };

    // With the menu closed B blanks; open, the field takes every key.
    w->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(w));
    QTest::keyClick(w, Qt::Key_B);
    REQUIRE(live->global_blank());
    QTest::keyClick(w, Qt::Key_B);
    REQUIRE_FALSE(blank_or_frozen());
    open_menu();
    type_text(w, QStringLiteral("  bft 1  b"));
    CHECK(live->message().isEmpty());
    CHECK_FALSE(blank_or_frozen());
    QTest::keyClick(w, Qt::Key_Return);
    wait_closed();
    CHECK(live->message() == QStringLiteral("bft 1 b"));
    CHECK_FALSE(blank_or_frozen());
    CHECK(button->property("toggled").toBool());

    // Escape sends nothing; opened again, the message up is there to change.
    open_menu();
    CHECK(field_text() == QStringLiteral("bft 1 b"));
    type_text(w, QStringLiteral("Other"));
    QTest::keyClick(w, Qt::Key_Escape);
    wait_closed();
    CHECK(live->message() == QStringLiteral("bft 1 b"));
    open_menu();
    CHECK(field_text() == QStringLiteral("bft 1 b"));
    type_text(w, QStringLiteral("Other"));
    press("messageSend");
    wait_closed();
    CHECK(live->message() == QStringLiteral("Other"));

    // Enter with nothing typed takes it down, as Clear does.
    open_menu();
    QTest::keyClick(w, Qt::Key_Backspace);
    QTest::keyClick(w, Qt::Key_Return);
    wait_closed();
    CHECK(live->message().isEmpty());

    live->sendMessage(QStringLiteral("Again"));
    open_menu();
    press("messageClear");
    wait_closed();
    CHECK(live->message().isEmpty());
    CHECK_FALSE(button->property("toggled").toBool());
    ui.check_no_warnings();
}

// The rundown's Send to menu names the stack a selected row's type plays on,
// and follows it when the operator points the type elsewhere.
TEST_CASE("The rundown's type default names the stack the type plays on now", "[ui][stacks]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby")).isEmpty());
    QString lobby_id;
    for (const auto& stack : facade.library_show().session().stack_defs()) {
        if (stack.name == "Lobby") {
            lobby_id = QString::fromStdString(stack.id);
        }
    }
    REQUIRE_FALSE(lobby_id.isEmpty());
    seventhslide::model::Song song{.title = "Alpha", .lyrics = "[V1]\nOne"};
    const auto song_id = facade.song_repo()->insert(song);
    facade.library()->refresh_songs();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_song(*facade.library_show().rundown(), static_cast<qint64>(song_id)));
    const auto item_id = rundown_row(facade, 0, seventhslide::app::ServiceItemModel::ItemIdRole).toLongLong();

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("ServicePanel");
    QObject* menu = seventhslide::test::OperatorUi::component_under(panel, "StackSendMenu");
    REQUIRE(menu != nullptr);
    REQUIRE(panel->setProperty("stackMenuIds", QVariantList{item_id}));
    const QString first = menu->property("defaultLabel").toString();
    CHECK(first.startsWith(QStringLiteral("Type default (")));
    CHECK_FALSE(first.contains(QStringLiteral("Lobby")));
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("song"), lobby_id).isEmpty());
    CHECK(menu->property("defaultLabel").toString() == QStringLiteral("Type default (Lobby)"));
    ui.check_no_warnings();
}

// The controller's ⋯ menu (an AppMenu): it opens under its button, a toggle
// in it changes the focused stack's auto-advance and leaves it open, its
// interval field takes up to an hour, and Escape closes it.
TEST_CASE("The controller's options menu opens and its toggles apply", "[ui][controller]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    auto* w = ui.window();
    QObject* menu = ui.find_component("ControllerOptionsMenu");
    auto* button = menu->property("button").value<QQuickItem*>();
    REQUIRE(button != nullptr);
    const auto stack = facade.library_show().stacks()->focusedStackId();
    const auto loop = [&] {
        return facade.library_show().stacks()->autoAdvanceFor(stack).value(QStringLiteral("loop")).toBool();
    };
    REQUIRE_FALSE(loop());

    click(w, centre_of(button));
    QTest::qWait(20);
    REQUIRE(menu->property("visible").toBool());
    QQuickItem* row = seventhslide::test::visible_text_under(w->contentItem(), QStringLiteral("Loop"));
    REQUIRE(row != nullptr);
    click(w, centre_of(row));
    QTest::qWait(20);
    CHECK(loop());
    CHECK(menu->property("visible").toBool());  // a toggle leaves it open

    // An hour, the longest interval: a longer one is cut to it. Only the digits
    // are taken.
    QObject* field = seventhslide::test::control_on_row(w->contentItem(), "Interval", "DialogField");
    REQUIRE(QMetaObject::invokeMethod(field, "focusInput"));
    REQUIRE(QMetaObject::invokeMethod(field, "selectAll"));
    const auto interval = [&] {
        return facade.library_show().stacks()->autoAdvanceFor(stack).value(QStringLiteral("intervalSec")).toInt();
    };
    type_text(w, QStringLiteral("1,800"));
    QTest::keyClick(w, Qt::Key_Return);
    CHECK(interval() == 1800);
    REQUIRE(QMetaObject::invokeMethod(field, "selectAll"));
    type_text(w, QStringLiteral("5000"));
    QTest::keyClick(w, Qt::Key_Return);
    CHECK(interval() == 3600);

    QTest::keyClick(w, Qt::Key_Escape);
    QTest::qWait(20);
    CHECK_FALSE(menu->property("visible").toBool());
    ui.check_no_warnings();
}

TEST_CASE("A stack with Preview on shows Preview and Program side by side, and T takes it",
          "[ui][preview]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    using seventhslide::db::MediaKind;
    for (const char* file : {"a.png", "b.png", "c.png"}) {
        facade.media_repo()->upsert_file(MediaKind::Image, file, file);
    }
    const auto folder_id = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    for (const char* file : {"a.png", "b.png", "c.png"}) {
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder_id, file);
    }
    facade.refresh_library();
    const auto main = facade.library_show().stacks()->focusedStackId();

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    QObject* controller = ui.find_component("ControllerColumn");
    auto* preview_well = window->findChild<QQuickItem*>(QStringLiteral("previewWell"));
    auto* program_well = seventhslide::test::program_well(window);
    REQUIRE(preview_well != nullptr);
    REQUIRE(program_well != nullptr);
    const auto shown = [&](const QString& name) {
        return visible_named(window->contentItem(), name);
    };

    // One well while the stack has no Preview.
    CHECK_FALSE(preview_well->isVisible());
    CHECK(shown(QStringLiteral("takeTransition")) == nullptr);
    const int narrow = controller->property("minimumWidth").toInt();

    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    QTest::qWait(20);
    CHECK(preview_well->isVisible());
    CHECK(program_well->isVisible());
    CHECK(controller->property("minimumWidth").toInt() > narrow);
    // Nothing on either side: nothing can be taken.
    auto* take = shown(QStringLiteral("takeTransition"));
    REQUIRE(take != nullptr);
    CHECK_FALSE(take->isEnabled());

    // Cued: the Preview has it, the outputs not.
    REQUIRE(facade.library_show().live()->playImageFolder(static_cast<qint64>(folder_id)));
    QTest::qWait(20);
    CHECK(facade.library_show().preview()->totalLines() == 3);
    CHECK_FALSE(facade.library_show().program()->occupied());
    CHECK(take->isEnabled());

    // The keys drive the Program's well until the Preview's is worked.
    CHECK(program_well->property("keyed").toBool());
    CHECK_FALSE(preview_well->property("keyed").toBool());
    QTest::keyClick(window, Qt::Key_Right);
    CHECK(facade.library_show().preview()->lineCursor() == 0);
    // Its face's corner, clear of the thumbnails.
    auto* face = preview_well->findChild<QQuickItem*>(QStringLiteral("wellFace"));
    REQUIRE(face != nullptr);
    click(window, point_in(face, QPointF(3, 3)));
    CHECK(preview_well->property("keyed").toBool());
    CHECK_FALSE(program_well->property("keyed").toBool());
    QTest::keyClick(window, Qt::Key_Right);
    CHECK(facade.library_show().preview()->lineCursor() == 1);

    // T takes it where it was cued; the keys go back to the Program's well.
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == 1);
    CHECK_FALSE(facade.library_show().preview()->occupied());
    // Nothing cued, but what is live can go back.
    CHECK(take->isEnabled());
    CHECK(program_well->property("keyed").toBool());
    QTest::keyClick(window, Qt::Key_Right);
    CHECK(facade.library_show().program()->lineCursor() == 2);

    // Transition's ▾ (its right edge): a Fade's length, kept on this
    // computer, and a take by the Fade, what was live going back to the
    // Preview where it was.
    REQUIRE(facade.library_show().live()->playImageFolder(static_cast<qint64>(folder_id)));
    QTest::qWait(20);
    const int was_live = facade.library_show().program()->lineCursor();
    REQUIRE(was_live > 0);
    REQUIRE(take->isEnabled());
    const auto open_take_menu = [&] {
        click(window, point_in(take, [](QSizeF s) { return QPointF(s.width() - 6, s.height() / 2); }));
        QTest::qWait(20);
    };
    const auto content_transition = [&facade] {
        return facade.library_show().session().scene_frames().front().content_transition;
    };
    open_take_menu();
    // Its + (the top of the field's right edge) adds a tenth of a second.
    auto* length = shown(QStringLiteral("takeFadeLength"));
    REQUIRE(length != nullptr);
    click(window, point_in(length, [](QSizeF s) { return QPointF(s.width() - 6, s.height() / 4); }));
    QTest::qWait(20);
    CHECK(facade.library_show().stacks()->takeFadeMs() == 600);
    auto* fade = shown(QStringLiteral("takeFade"));
    REQUIRE(fade != nullptr);
    click(window, centre_of(fade));
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == 0);
    CHECK(facade.library_show().preview()->lineCursor() == was_live);
    CHECK(content_transition().type == seventhslide::model::TransitionType::Fade);
    CHECK(content_transition().duration_ms == 600);
    // The take closed it.
    CHECK(shown(QStringLiteral("takeFade")) == nullptr);

    // By a Cut, and back again by Transition, the theme's way.
    open_take_menu();
    auto* cut = shown(QStringLiteral("takeCut"));
    REQUIRE(cut != nullptr);
    click(window, centre_of(cut));
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == was_live);
    CHECK(content_transition().type == seventhslide::model::TransitionType::Cut);
    click(window, centre_of(take));
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == 0);
    CHECK(facade.library_show().preview()->lineCursor() == was_live);

    // Blanked in its own well, what is cued goes live blanked, and what was
    // live comes back as it was; taken back, each blank goes with its side.
    const std::string stack = main.toStdString();
    auto* cued_blank = visible_named(preview_well, QStringLiteral("transport_blank"));
    auto* live_blank = visible_named(program_well, QStringLiteral("transport_blank"));
    REQUIRE(cued_blank != nullptr);
    REQUIRE(live_blank != nullptr);
    REQUIRE(cued_blank->isEnabled());
    click(window, centre_of(cued_blank));
    QTest::qWait(20);
    CHECK(facade.library_show().session().preview_is_blank(stack));
    CHECK(cued_blank->property("toggled").toBool());
    CHECK_FALSE(live_blank->property("toggled").toBool());
    CHECK(shown(QStringLiteral("takeHeld")) == nullptr);
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == was_live);
    CHECK(facade.library_show().session().stack_is_blank(stack));
    CHECK_FALSE(facade.library_show().session().preview_is_blank(stack));
    CHECK(live_blank->property("toggled").toBool());
    CHECK_FALSE(cued_blank->property("toggled").toBool());
    // Blanked, the take still shows: what is cued is not.
    CHECK(shown(QStringLiteral("takeHeld")) == nullptr);
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK(facade.library_show().program()->lineCursor() == 0);
    CHECK_FALSE(facade.library_show().session().stack_is_blank(stack));
    CHECK(facade.library_show().session().preview_is_blank(stack));
    CHECK(cued_blank->property("toggled").toBool());

    // Cleared in its own well: what is live stays and the keys go back to
    // it; T sends it back to the Preview, and T again takes it live.
    click(window, point_in(face, QPointF(3, 3)));
    auto* clear = shown(QStringLiteral("transport_clear"));
    REQUIRE(clear != nullptr);
    click(window, centre_of(clear));
    QTest::qWait(20);
    CHECK_FALSE(facade.library_show().preview()->occupied());
    CHECK_FALSE(facade.library_show().session().preview_is_blank(stack));
    CHECK_FALSE(cued_blank->isEnabled());
    QTest::keyClick(window, Qt::Key_Right);
    CHECK(facade.library_show().program()->lineCursor() == 1);
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK_FALSE(facade.library_show().program()->occupied());
    CHECK(facade.library_show().preview()->occupied());
    CHECK(facade.library_show().preview()->lineCursor() == 1);
    CHECK(take->isEnabled());
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK(facade.library_show().program()->occupied());
    CHECK(facade.library_show().program()->lineCursor() == 1);
    CHECK_FALSE(facade.library_show().preview()->occupied());

    // Frozen and taken off the air, the outputs hold: the take says so, and
    // the Program's Freeze, lit, lets go.
    REQUIRE(facade.library_show().stacks()->toggleStackFreeze(main));
    QTest::keyClick(window, Qt::Key_T);
    QTest::qWait(20);
    CHECK_FALSE(facade.library_show().program()->occupied());
    CHECK(facade.library_show().session().stack_is_frozen(stack));
    CHECK(shown(QStringLiteral("takeHeld")) != nullptr);
    auto* live_freeze = visible_named(program_well, QStringLiteral("transport_freeze"));
    REQUIRE(live_freeze != nullptr);
    CHECK(live_freeze->isEnabled());
    CHECK(live_freeze->property("toggled").toBool());
    click(window, centre_of(live_freeze));
    QTest::qWait(20);
    CHECK_FALSE(facade.library_show().session().stack_is_frozen(stack));
    CHECK(shown(QStringLiteral("takeHeld")) == nullptr);
    CHECK_FALSE(live_freeze->isEnabled());

    // Preview off: one well again.
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, false).isEmpty());
    QTest::qWait(20);
    CHECK_FALSE(preview_well->isVisible());
    CHECK(controller->property("minimumWidth").toInt() == narrow);
    ui.check_no_warnings();
}

namespace {

/// A song of ``verses`` four-line verses, every line its own, ``word`` and
/// its place: more lines than a well shows at once.
seventhslide::model::Song long_song(const std::string& title, const std::string& word,
                                    int verses = 10)
{
    seventhslide::model::Song song;
    song.title = title;
    for (int v = 1; v <= verses; ++v) {
        song.lyrics += "[V" + std::to_string(v) + "]\n";
        for (int l = 1; l <= 4; ++l) {
            song.lyrics += word + " " + std::to_string(v) + "." + std::to_string(l) + "\n";
        }
        song.lyrics += "\n";
        song.verse_order += (v > 1 ? " v" : "v") + std::to_string(v);
    }
    return song;
}

/// ``view``'s scroll (a ListView's or GridView's contentY).
qreal content_y(const QQuickItem* view)
{
    return view->property("contentY").toReal();
}

/// The Controller's take (Transition), as its button calls it.
bool take_by_controller(QObject* controller)
{
    QVariant taken;
    REQUIRE(QMetaObject::invokeMethod(controller, "take", Q_RETURN_ARG(QVariant, taken),
                                      Q_ARG(QVariant, QVariant())));
    return taken.toBool();
}

/// Once ``view`` has stopped scrolling (a follow under way has ended): its
/// scroll the same over a few frames running.
qreal settled_y(const QQuickItem* view)
{
    qreal last = content_y(view);
    int still = 0;
    QElapsedTimer clock;
    clock.start();
    while (still < 3 && clock.elapsed() < 5000) {
        QTest::qWait(30);
        const qreal now = content_y(view);
        still = std::abs(now - last) < 0.01 ? still + 1 : 0;
        last = now;
    }
    REQUIRE(still == 3);
    return last;
}

/// ``view`` stays at ``y`` over the next few frames: nothing scrolls it.
void stays_at(QQuickItem* view, qreal y)
{
    // Longer than either follow's animation (280 ms for lines, 220 for thumbs).
    for (int i = 0; i < 8; ++i) {
        QTest::qWait(50);
        INFO("after " << (i + 1) * 50 << " ms");
        CHECK(content_y(view) == Catch::Approx(y).margin(0.5));
    }
}

}  // namespace

TEST_CASE("A take puts each well's lines where the other well's stood, not scrolled there",
          "[ui][preview][scroll]")
{
    MemoryFacade facade;
    const auto main = facade.library_show().stacks()->focusedStackId();
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    // Library songs, not service rows: neither side has a rundown item to
    // tell them apart by.
    facade.library_show().live()->play_song(long_song("Live", "Shine"), seventhslide::session::Land::Live);
    facade.library_show().live()->play_song(long_song("Cued", "Rise"));
    REQUIRE(facade.library_show().program()->totalLines() == 40);
    REQUIRE(facade.library_show().preview()->totalLines() == 40);

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    QObject* controller = ui.find_component("ControllerColumn");
    auto* program_well = seventhslide::test::program_well(window);
    auto* preview_well = window->findChild<QQuickItem*>(QStringLiteral("previewWell"));
    REQUIRE(program_well != nullptr);
    REQUIRE(preview_well != nullptr);
    auto* live_lines = program_well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    auto* cued_lines = preview_well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    REQUIRE(live_lines != nullptr);
    REQUIRE(cued_lines != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return program_well->height() > 100; }));
    REQUIRE(live_lines->isVisible());
    REQUIRE(cued_lines->isVisible());
    // Both lists scroll: forty lines are more than a well shows.
    REQUIRE(live_lines->property("contentHeight").toReal() > live_lines->height() * 1.5);

    // Each followed to a line of its own, and the cued one scrolled on by
    // hand past where it followed to.
    REQUIRE(facade.library_show().program()->jumpToLine(30));
    REQUIRE(facade.library_show().preview()->jumpToLine(12));
    (void)settled_y(live_lines);
    REQUIRE(cued_lines->setProperty("contentY", settled_y(cued_lines) + 50));
    const qreal live_y = content_y(live_lines);
    const qreal cued_y = content_y(cued_lines);
    REQUIRE(live_y > 0);
    REQUIRE(cued_y > 0);
    REQUIRE(std::abs(live_y - cued_y) > 50);

    // Taken: each well shows what the other did, where the other had it, at
    // once and from then on; neither scrolls down to it from the top.
    REQUIRE(take_by_controller(controller));
    CHECK(facade.library_show().program()->lineCursor() == 12);
    CHECK(facade.library_show().preview()->lineCursor() == 30);
    CHECK(content_y(live_lines) == Catch::Approx(cued_y).margin(0.5));
    CHECK(content_y(cued_lines) == Catch::Approx(live_y).margin(0.5));
    stays_at(live_lines, cued_y);
    stays_at(cued_lines, live_y);

    // With Follow live line off, the same: each list comes back where it was.
    REQUIRE(controller->setProperty("autoScroll", false));
    REQUIRE(take_by_controller(controller));
    CHECK(content_y(live_lines) == Catch::Approx(live_y).margin(0.5));
    CHECK(content_y(cued_lines) == Catch::Approx(cued_y).margin(0.5));
    stays_at(live_lines, live_y);
    stays_at(cued_lines, cued_y);
    REQUIRE(controller->setProperty("autoScroll", true));

    // A step within what is live still scrolls to it, as it did. From mid
    // song, so neither line is past where the list stops, however tall.
    REQUIRE(facade.library_show().program()->jumpToLine(20));
    const qreal mid_y = settled_y(live_lines);
    REQUIRE(QMetaObject::invokeMethod(controller, "navigateNext"));
    CHECK(facade.library_show().program()->lineCursor() > 20);
    CHECK(content_y(live_lines) == Catch::Approx(mid_y).margin(0.5));
    const qreal stepped_y = settled_y(live_lines);
    CHECK(stepped_y > mid_y);

    // Another stack's tab, far into a song of its own: shown on its line at
    // once, not scrolled down to it from the top, each time it is shown.
    const auto lobby = new_stack(facade, "Lobby", "info");
    facade.library_show().stacks()->armSendTo(lobby);
    facade.library_show().live()->play_song(long_song("Lobby", "Sing"), seventhslide::session::Land::Live);
    facade.library_show().stacks()->setFocusedStackId(lobby);
    REQUIRE(facade.library_show().stacks()->focusedStackId() == lobby);
    REQUIRE(facade.library_show().program()->jumpToLine(25));
    const qreal lobby_y = settled_y(live_lines);
    REQUIRE(lobby_y > 0);
    facade.library_show().stacks()->setFocusedStackId(main);
    CHECK(content_y(live_lines) == Catch::Approx(stepped_y).margin(0.5));
    stays_at(live_lines, stepped_y);
    facade.library_show().stacks()->setFocusedStackId(lobby);
    CHECK(content_y(live_lines) == Catch::Approx(lobby_y).margin(0.5));
    stays_at(live_lines, lobby_y);

    ui.check_no_warnings();
}

TEST_CASE("With Follow live line off the line list stays where it is", "[ui][scroll]")
{
    MemoryFacade facade;
    facade.library_show().live()->play_song(long_song("Live", "Shine"), seventhslide::session::Land::Live);
    REQUIRE(facade.library_show().program()->totalLines() == 40);

    OperatorUi ui(facade);
    auto* well = seventhslide::test::program_well(ui.window());
    REQUIRE(well != nullptr);
    auto* lines = well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    REQUIRE(lines != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return well->height() > 100; }));
    REQUIRE(settled_y(lines) == 0);

    // The live line goes out of sight below, and with the list scrolled
    // down, out of sight above.
    REQUIRE(ui.find_component("ControllerColumn")->setProperty("autoScroll", false));
    REQUIRE(facade.library_show().program()->jumpToLine(30));
    stays_at(lines, 0);
    REQUIRE(lines->setProperty("contentY", 300));
    REQUIRE(facade.library_show().program()->jumpToLine(0));
    stays_at(lines, 300);

    // Its lines listed anew, by another stack's tab and back: on the live
    // line at once.
    REQUIRE(facade.library_show().program()->jumpToLine(20));
    auto* stacks = facade.library_show().stacks();
    const auto main = stacks->focusedStackId();
    stacks->setFocusedStackId(new_stack(facade, "Lobby", "info"));
    REQUIRE(stacks->focusedStackId() != main);
    stacks->setFocusedStackId(main);
    const qreal row = well->property("lineRowHeight").toReal() + lines->property("spacing").toReal();
    const qreal live_top = 20 * row - content_y(lines);
    CHECK(live_top >= 0);
    CHECK(live_top + row <= lines->height());
    stays_at(lines, content_y(lines));
    ui.check_no_warnings();
}

TEST_CASE("The line list stays where it is after a program was open", "[ui][scroll][signage]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    auto live = long_song("Live", "Shine");
    const auto song = facade.song_repo()->insert(live);
    auto& show = facade.library_show();
    REQUIRE(add_song(*show.rundown(), song));
    const auto made = facade.programs()->createProgram(QStringLiteral("Lobby"));
    const auto lobby = made.value(QStringLiteral("id")).toLongLong();

    OperatorUi ui(facade);
    auto* well = seventhslide::test::program_well(ui.window());
    REQUIRE(well != nullptr);
    auto* lines = well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    REQUIRE(lines != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return well->height() > 100; }));
    REQUIRE(ui.find_component("ControllerColumn")->setProperty("autoScroll", false));
    REQUIRE(show.live()->selectServiceItem(0, true));
    REQUIRE(show.program()->totalLines() == 40);
    REQUIRE(show.program()->jumpToLine(20));

    // The program is worked while it is open, so the well follows its side.
    REQUIRE(facade.openProgram(lobby).isEmpty());
    REQUIRE(add_song(*facade.shown_show().rundown(), song));
    facade.closeProgram();

    // Closed, the list is on the live line again, and then stays where it is put.
    const qreal row = well->property("lineRowHeight").toReal() + lines->property("spacing").toReal();
    const qreal live_top = 20 * row - settled_y(lines);
    CHECK(live_top >= 0);
    CHECK(live_top + row <= lines->height());
    REQUIRE(lines->setProperty("contentY", 100));
    REQUIRE(show.program()->jumpToLine(30));
    stays_at(lines, 100);
    ui.check_no_warnings();
}

TEST_CASE("A take puts each well's thumbnails where the other well's stood",
          "[ui][preview][scroll]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    using seventhslide::db::MediaKind;
    // Two folders of forty pictures each: more rows than a well shows.
    std::vector<qint64> folders;
    for (const char* folder : {"First", "Second"}) {
        const auto folder_id = facade.media_repo()->folders(MediaKind::Image).create(folder);
        for (int i = 0; i < 40; ++i) {
            const std::string file = std::string(folder) + "-" + std::to_string(i) + ".png";
            facade.media_repo()->upsert_file(MediaKind::Image, file, file);
            (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder_id, file);
        }
        facade.refresh_library();
        folders.push_back(static_cast<qint64>(folder_id));
    }
    const auto main = facade.library_show().stacks()->focusedStackId();
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    QObject* controller = ui.find_component("ControllerColumn");
    auto* program_well = seventhslide::test::program_well(window);
    auto* preview_well = window->findChild<QQuickItem*>(QStringLiteral("previewWell"));
    REQUIRE(program_well != nullptr);
    REQUIRE(preview_well != nullptr);
    auto* live_thumbs = program_well->findChild<QQuickItem*>(QStringLiteral("wellGallery"));
    auto* cued_thumbs = preview_well->findChild<QQuickItem*>(QStringLiteral("wellGallery"));
    REQUIRE(live_thumbs != nullptr);
    REQUIRE(cued_thumbs != nullptr);

    // Laid out: the wells have their size.
    REQUIRE(QTest::qWaitFor([&] { return program_well->height() > 100; }));

    // The first folder live far into it, the second cued not so far.
    REQUIRE(facade.library_show().live()->playImageFolder(folders[0], 34, /*live=*/true));
    REQUIRE(facade.library_show().live()->playImageFolder(folders[1], 9));
    QTest::qWait(50);
    REQUIRE(live_thumbs->isVisible());
    REQUIRE(cued_thumbs->isVisible());
    // The cued thumbs scrolled on by hand, so where they land after the take
    // is told apart from where a follow would put them.
    const qreal live_y = settled_y(live_thumbs);
    REQUIRE(cued_thumbs->setProperty("contentY", settled_y(cued_thumbs) + 20));
    const qreal cued_y = content_y(cued_thumbs);
    REQUIRE(live_y > 0);
    REQUIRE(cued_y > 0);
    REQUIRE(std::abs(live_y - cued_y) > 1);

    REQUIRE(take_by_controller(controller));
    CHECK(facade.library_show().program()->lineCursor() == 9);
    CHECK(facade.library_show().preview()->lineCursor() == 34);
    CHECK(content_y(live_thumbs) == Catch::Approx(cued_y).margin(0.5));
    CHECK(content_y(cued_thumbs) == Catch::Approx(live_y).margin(0.5));
    stays_at(live_thumbs, cued_y);
    stays_at(cued_thumbs, live_y);

    // Lines cued over thumbnails live: each well turns to the other's kind
    // of list, and each list is where it stood in the other well.
    auto* live_lines = program_well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    auto* cued_lines = preview_well->findChild<QQuickItem*>(QStringLiteral("wellLines"));
    REQUIRE(live_lines != nullptr);
    REQUIRE(cued_lines != nullptr);
    facade.library_show().live()->play_song(long_song("Cued", "Rise"));
    REQUIRE(facade.library_show().preview()->jumpToLine(20));
    const qreal song_y = settled_y(cued_lines);
    REQUIRE(cued_lines->isVisible());
    REQUIRE(song_y > 0);
    const qreal thumbs_y = content_y(live_thumbs);
    REQUIRE(thumbs_y > 0);
    REQUIRE(take_by_controller(controller));
    REQUIRE(live_lines->isVisible());
    REQUIRE(cued_thumbs->isVisible());
    CHECK(content_y(live_lines) == Catch::Approx(song_y).margin(0.5));
    CHECK(content_y(cued_thumbs) == Catch::Approx(thumbs_y).margin(0.5));
    stays_at(live_lines, song_y);
    stays_at(cued_thumbs, thumbs_y);

    ui.check_no_warnings();
}

// The operator window starts with what it shows. Each window, page and dialog
// is made the first time it is asked for, and kept.
TEST_CASE("The operator window builds no window until it is opened", "[ui]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    for (const char* name : {"AppSettingsDialog", "CollaborationWindow", "OutputEditDialog",
                             "SongEditDialog", "SaveAsFreeformDialog", "ServicePickerDialog",
                             "ServiceSettingsDialog", "SongImportDialog", "StreamDialog",
                             "ExportImagesDialog", "ExportSongSheetsDialog", "ConvertDialog", "DownloadDialog",
                             "WebPageDialog", "FreeformImportDialog", "SlideEditorWindow"}) {
        INFO("built " << name);
        CHECK(ui.built_component(name) == nullptr);
    }
    // Asking for what is inside a window not opened (a Settings page's state,
    // the Collaboration window's panel) makes nothing.
    CHECK(OperatorUi::component_under(ui.window(), "SettingsSyncState") == nullptr);
    CHECK(OperatorUi::component_under(ui.window(), "CollaborationPanel") == nullptr);
    CHECK(ui.built_component("AppSettingsDialog") == nullptr);
    CHECK(ui.built_component("CollaborationWindow") == nullptr);

    // The slide editor is made when a document opens, and shows it as it
    // always has; closed and opened again, it is the same window.
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));
    auto* edit = facade.slideEdit();
    const auto first = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    const auto second = facade.freeformLibrary()->createFreeform(QStringLiteral("Offering"));
    REQUIRE(edit->openFreeform(first));
    auto* editor = qobject_cast<QQuickItem*>(ui.built_component("SlideEditorWindow"));
    REQUIRE(editor != nullptr);
    QObject* editState = need_qml_object(editor, "SlideEditState");
    const auto* name = editor->findChild<QObject*>(QStringLiteral("slideEditorName"));
    REQUIRE(name != nullptr);
    CHECK(editor->isVisible());
    CHECK(editor->parentItem() == ui.window()->contentItem());
    CHECK(editor->width() == ui.window()->width());
    CHECK(name->property("text").toString() == QStringLiteral("Welcome"));
    CHECK(editor->hasActiveFocus());
    REQUIRE(editState->setProperty("ribbonTab", QStringLiteral("insert")));
    edit->cancel();
    CHECK_FALSE(editor->isVisible());
    REQUIRE(edit->openFreeform(second));
    CHECK(ui.built_component("SlideEditorWindow") == editor);
    CHECK(editor->isVisible());
    CHECK(name->property("text").toString() == QStringLiteral("Offering"));
    CHECK(editState->property("ribbonTab").toString() == QStringLiteral("home"));
    edit->cancel();

    // The bar's Settings makes Settings, with the page it opens on.
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(QMetaObject::invokeMethod(bar, "settingsRequested"));
    QObject* settings = ui.built_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    CHECK(settings->property("open").toBool());
    CHECK(ui.built_component("SettingsGeneralPanel") != nullptr);
    CHECK(ui.built_component("SettingsSyncPanel") == nullptr);
    REQUIRE(settings->setProperty("tab", QStringLiteral("sync")));
    CHECK(ui.built_component("SettingsSyncPanel") != nullptr);
    ui.check_no_warnings();
}

// A secret typed in a field is dots, even while it is typed: the web
// remote's PIN on Remote & API as the admin password.
TEST_CASE("A PIN is shown as dots while it is typed", "[ui][settings]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));

    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("remote")));
    auto* pin_switch = settings->findChild<QQuickItem*>(QStringLiteral("remotePinSwitch"));
    REQUIRE(pin_switch != nullptr);
    REQUIRE(QMetaObject::invokeMethod(pin_switch, "toggled"));
    auto* pin = settings->findChild<QQuickItem*>(QStringLiteral("remotePin"));
    REQUIRE(pin != nullptr);
    QQuickItem* input = nullptr;
    for (auto* item : pin->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickTextInput")) {
            input = item;
        }
    }
    REQUIRE(input != nullptr);
    input->forceActiveFocus();
    REQUIRE(input->hasActiveFocus());
    type_text(ui.window(), QStringLiteral("4321"));
    CHECK(input->property("text").toString() == QStringLiteral("4321"));
    CHECK(input->property("echoMode").toInt() == 2);  // TextInput.Password
    CHECK_FALSE(input->property("displayText").toString().contains(QStringLiteral("4321")));
    ui.check_no_warnings();
}
