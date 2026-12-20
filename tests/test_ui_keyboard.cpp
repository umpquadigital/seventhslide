// The keyboard and the shared controls (src/ui/controls): where Tab reaches,
// what presses a control, and the operator window, whose plain keys work the
// live output whatever was clicked last.

#include "live_controller.hpp"
#include "media_controller.hpp"
#include "operator_ui.hpp"
#include "test_qml.hpp"
#include "test_qt_app.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

#include <seventhslide/session/session.hpp>

#include <string>

namespace {

using seventhslide::app::SessionFacade;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::is_qml_type;
using seventhslide::test::laid_out;
using seventhslide::test::OperatorUi;
using seventhslide::test::QmlScene;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_text_under;

QQuickWindow* show(QmlScene& scene, const char* qml)
{
    auto* window = qobject_cast<QQuickWindow*>(scene.create(
        qml, QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/"))));
    REQUIRE(window != nullptr);
    window->show();
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    laid_out(window);
    return window;
}

QQuickItem* item(QQuickWindow* window, const char* name)
{
    auto* found = window->findChild<QQuickItem*>(QString::fromLatin1(name));
    INFO(name);
    REQUIRE(found != nullptr);
    return found;
}

/// Whether ``control`` shows the keyboard's outline.
bool ringed(QQuickItem* control)
{
    for (QQuickItem* child : control->childItems()) {
        if (is_qml_type(child, "FocusRing")) {
            return child->isVisible();
        }
    }
    return false;
}

/// The objectName of the item with the keyboard, or of the nearest item
/// round it that has one.
std::string focused(QQuickWindow* window)
{
    for (QQuickItem* at = window->activeFocusItem(); at != nullptr; at = at->parentItem()) {
        if (!at->objectName().isEmpty()) {
            return at->objectName().toStdString();
        }
    }
    return {};
}

}  // namespace

TEST_CASE("Tab reaches a button, and Space, Return or Enter presses it", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    Column {
        Ui.AppButton { objectName: "first"; label: "First" }
        Ui.AppButton { objectName: "off"; label: "Off"; enabled: false }
        Ui.IconPickerCell { objectName: "icons"; icons: ["music"]; current: "music" }
        Ui.AppButton { objectName: "last"; label: "Last"; primary: true }
    }
}
)QML");
    auto* first = item(window, "first");
    auto* last = item(window, "last");
    const QSignalSpy presses(first, SIGNAL(clicked()));

    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(focused(window) == "first");
    CHECK(ringed(first));
    for (const auto key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Enter}) {
        INFO("key " << key);
        const auto before = presses.count();
        QTest::keyClick(window, key);
        CHECK(presses.count() == before + 1);
    }
    // With Ctrl they are somebody else's.
    QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
    CHECK(presses.count() == 3);

    // One that is off is passed over.
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(focused(window) == "icons");
    CHECK_FALSE(ringed(first));
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(focused(window) == "last");
    CHECK(ringed(last));
    QTest::keyClick(window, Qt::Key_Backtab);
    CHECK(focused(window) == "icons");
}

TEST_CASE("A key held down presses a button once, as it is let go", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    Ui.AppButton { objectName: "button"; label: "Press" }
}
)QML");
    auto* button = item(window, "button");
    const QSignalSpy presses(button, SIGNAL(clicked()));
    const auto key = [&](QEvent::Type type, bool repeat, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent event(type, Qt::Key_Return, modifiers, QStringLiteral("\r"), repeat);
        QCoreApplication::sendEvent(window, &event);
    };

    // Let go over it, having gone down elsewhere: not a press of it.
    QTest::keyClick(window, Qt::Key_Tab);
    key(QEvent::KeyRelease, false);
    CHECK(presses.count() == 0);

    key(QEvent::KeyPress, false);
    for (int i = 0; i < 3; ++i) {
        key(QEvent::KeyRelease, true);
        key(QEvent::KeyPress, true);
    }
    CHECK(presses.count() == 0);
    key(QEvent::KeyRelease, false);
    CHECK(presses.count() == 1);

    // Let go with Ctrl down, it is dropped, and a later release is no press.
    key(QEvent::KeyPress, false);
    key(QEvent::KeyRelease, false, Qt::ControlModifier);
    key(QEvent::KeyRelease, false);
    CHECK(presses.count() == 1);
}

TEST_CASE("A window that refuses to save leaves the keys on its Save", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 600; height: 400
    Ui.WindowShell { objectName: "shell"; anchors.fill: parent; title: "Window" }
}
)QML");
    const QSignalSpy accepted(item(window, "shell"), SIGNAL(accepted()));
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Tab);
    auto* save = window->activeFocusItem();
    REQUIRE(save != nullptr);
    REQUIRE(save->property("label").toString() == QStringLiteral("Save"));
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(accepted.count() == 1);
    CHECK(window->activeFocusItem() == save);
    CHECK(ringed(save));
}

TEST_CASE("A click gives a button neither the keyboard nor its outline", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    Column {
        Ui.DialogField { objectName: "field"; width: 100 }
        Ui.AppButton { objectName: "plain"; label: "Plain" }
        Ui.AppButton { objectName: "takes"; label: "Takes"; takesFocus: true }
    }
}
)QML");
    auto* field = item(window, "field");
    auto* plain = item(window, "plain");
    auto* takes = item(window, "takes");
    const QSignalSpy plain_presses(plain, SIGNAL(clicked()));
    const QSignalSpy takes_presses(takes, SIGNAL(clicked()));
    REQUIRE(QMetaObject::invokeMethod(field, "focusInput"));

    click(window, centre_of(plain));
    CHECK(plain_presses.count() == 1);
    CHECK(focused(window) == "field");
    CHECK_FALSE(ringed(plain));

    // One that takes the caret out of a field does, and no key presses it.
    click(window, centre_of(takes));
    CHECK(takes_presses.count() == 1);
    CHECK_FALSE(field->property("inputFocused").toBool());
    CHECK_FALSE(ringed(takes));
    QTest::keyClick(window, Qt::Key_Space);
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(takes_presses.count() == 1);
    CHECK(plain_presses.count() == 1);
}

TEST_CASE("Down opens a split button's menu", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    Column {
        Ui.AppButton { objectName: "split"; label: "Add"; splitMenu: true }
        Ui.AppButton { objectName: "plain"; label: "Plain" }
    }
}
)QML");
    const QSignalSpy split(item(window, "split"), SIGNAL(menuClicked()));
    const QSignalSpy plain(item(window, "plain"), SIGNAL(menuClicked()));
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Down);
    CHECK(split.count() == 1);
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Down);
    CHECK(plain.count() == 0);
}

TEST_CASE("A footer's buttons are reached in the order they stand", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 400; height: 100
    Ui.FooterButtons { objectName: "footer"; cancelName: "cancel"; acceptName: "accept" }
}
)QML");
    const QSignalSpy accepted(item(window, "footer"), SIGNAL(accepted()));
    const QSignalSpy canceled(item(window, "footer"), SIGNAL(canceled()));
    CHECK(centre_of(item(window, "cancel")).x() < centre_of(item(window, "accept")).x());
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(focused(window) == "cancel");
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(focused(window) == "accept");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(accepted.count() == 1);
    CHECK(canceled.count() == 0);
}

TEST_CASE("What Tab comes to is scrolled into view, a button or a field", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 120
    Flickable {
        objectName: "page"
        anchors.fill: parent
        contentHeight: column.height
        Column {
            id: column
            spacing: 20
            Repeater {
                model: 8
                Ui.AppButton { required property int index; objectName: "b" + index; label: "Button" }
            }
            Ui.DialogField { objectName: "field"; width: 100 }
        }
    }
}
)QML");
    auto* page = item(window, "page");
    for (const char* name : {"b0", "b1", "b2", "b3", "b4", "b5", "b6", "b7", "field"}) {
        QTest::keyClick(window, Qt::Key_Tab);
        INFO("at " << name);
        CHECK(focused(window) == name);
        auto* at = window->activeFocusItem();
        REQUIRE(at != nullptr);
        const auto top = at->mapToItem(page, QPointF(0, 0)).y();
        CHECK(top >= 0);
        CHECK(top + at->height() <= page->height());
    }
}

TEST_CASE("Tab stays in the card on top, and a card opens with nothing in it ready to press", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 600; height: 400
    property alias sheet: sheet
    property alias card: card
    Ui.AppButton { objectName: "underneath"; label: "Underneath" }
    Ui.ModalWindow {
        id: sheet
        objectName: "sheet"
        Column {
            Ui.DialogField { objectName: "sheetField"; width: 100 }
            Ui.AppButton { objectName: "sheetButton"; label: "In the window" }
        }
    }
    Ui.AppDialog {
        id: card
        objectName: "card"
        danger: true
        acceptLabel: "Delete"
        Ui.DialogField { objectName: "cardField"; width: 100 }
    }
}
)QML");
    auto* sheet = window->property("sheet").value<QQuickItem*>();
    auto* card = window->property("card").value<QQuickItem*>();
    REQUIRE(sheet != nullptr);
    REQUIRE(card != nullptr);
    const QSignalSpy accepted(card, SIGNAL(accepted()));
    const auto walk = [&](const QQuickItem* within) {
        for (const auto key : {Qt::Key_Tab, Qt::Key_Backtab}) {
            for (int i = 0; i < 7; ++i) {
                QTest::keyClick(window, key);
                INFO("at " << focused(window));
                REQUIRE(window->activeFocusItem() != nullptr);
                CHECK(within->isAncestorOf(window->activeFocusItem()));
            }
        }
    };

    REQUIRE(sheet->setProperty("open", true));
    laid_out(window);
    walk(sheet);
    REQUIRE(card->setProperty("open", true));
    REQUIRE(QTest::qWaitFor([&] { return card->hasActiveFocus(); }, 5000));
    laid_out(window);
    walk(card);
    REQUIRE(card->setProperty("open", false));
    REQUIRE(sheet->setProperty("open", false));

    // Nothing had the keyboard as it opened: its accept, pressed from the
    // keyboard, lets go of it.
    for (int n = 0; window->activeFocusItem() != window->contentItem() && n < 16; ++n) {
        window->activeFocusItem()->setFocus(false);
    }
    REQUIRE(window->activeFocusItem() == window->contentItem());
    REQUIRE(card->setProperty("open", true));
    REQUIRE(QTest::qWaitFor([&] { return card->hasActiveFocus(); }, 5000));
    for (int i = 0; i < 3; ++i) {
        QTest::keyClick(window, Qt::Key_Tab);
    }
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(accepted.count() == 1);
    CHECK_FALSE(card->property("open").toBool());

    REQUIRE(card->setProperty("open", true));
    REQUIRE(QTest::qWaitFor([&] { return card->hasActiveFocus(); }, 5000));
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(accepted.count() == 1);
    CHECK(card->property("open").toBool());
}

TEST_CASE("The operator window's keys work the live output whatever was clicked last", "[ui][keyboard][shortcuts]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    using seventhslide::db::MediaKind;
    const auto folder = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    for (const char* file : {"a.png", "b.png", "c.png", "d.png"}) {
        facade.media_repo()->upsert_file(MediaKind::Image, file, file);
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, file);
    }
    facade.refresh_library();
    REQUIRE(facade.library_show().rundown()->addImageFolder(static_cast<qint64>(folder)));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    auto* program = facade.library_show().program();
    REQUIRE(program->totalLines() == 4);

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(window != nullptr);
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    laid_out(window);

    // No key but the live ones does anything, and none moves the keyboard.
    const auto live_keys_only = [&] {
        const auto* before = window->activeFocusItem();
        const int line = program->lineCursor();
        for (const auto key : {Qt::Key_Tab, Qt::Key_Backtab, Qt::Key_Space}) {
            INFO("key " << key);
            QTest::keyClick(window, key);
            CHECK(window->activeFocusItem() == before);
            CHECK(program->lineCursor() == line);
        }
        QTest::keyClick(window, Qt::Key_Right);
        CHECK(program->lineCursor() == line + 1);
        QTest::keyClick(window, Qt::Key_Left);
        CHECK(program->lineCursor() == line);
        QTest::keyClick(window, Qt::Key_B);
        CHECK(facade.library_show().live()->global_blank());
        QTest::keyClick(window, Qt::Key_B);
        CHECK_FALSE(facade.library_show().live()->global_blank());
    };
    live_keys_only();

    // Nothing in the window is a stop.
    for (QQuickItem* at : visible_items_of(window->contentItem(), "QQuickItem")) {
        INFO(at->metaObject()->className() << " " << at->objectName().toStdString());
        CHECK_FALSE(at->activeFocusOnTab());
    }

    // A button clicked is pressed once, by the click.
    QQuickItem* freeze = nullptr;
    for (QQuickItem* at : visible_items_of(window->contentItem(), "QQuickItem")) {
        if (is_qml_type(at, "AppButton") && at->isEnabled()
            && at->property("toggledKind").toString() == QStringLiteral("freeze")) {
            freeze = at;
            break;
        }
    }
    REQUIRE(freeze != nullptr);
    const QSignalSpy presses(freeze, SIGNAL(clicked()));
    click(window, centre_of(freeze));
    REQUIRE(presses.count() == 1);
    live_keys_only();
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(presses.count() == 1);

    // A library tab, and the library's search left with Escape.
    QQuickItem* bibles = visible_text_under(window->contentItem(), QStringLiteral("Bibles"));
    REQUIRE(bibles != nullptr);
    click(window, centre_of(bibles));
    laid_out(window);
    live_keys_only();
    auto* search = window->findChild<QQuickItem*>(QStringLiteral("librarySearch"));
    REQUIRE(search != nullptr);
    click(window, centre_of(search));
    REQUIRE(search->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Escape);
    live_keys_only();

    // Even one a screen reader focuses answers none.
    freeze->forceActiveFocus();
    REQUIRE(freeze->hasActiveFocus());
    CHECK_FALSE(ringed(freeze));
    live_keys_only();
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(presses.count() == 1);

    // Settings takes Tab for its own while it is open, and gives the keys back.
    auto* settings = qobject_cast<QQuickItem*>(ui.find_component("AppSettingsDialog"));
    REQUIRE(settings != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    laid_out(window);
    bool button = false;
    for (int i = 0; i < 12; ++i) {
        QTest::keyClick(window, Qt::Key_Tab);
        REQUIRE(window->activeFocusItem() != nullptr);
        CHECK(settings->isAncestorOf(window->activeFocusItem()));
        button = button || ringed(window->activeFocusItem());
    }
    CHECK(button);
    REQUIRE(QMetaObject::invokeMethod(settings, "close"));
    laid_out(window);
    live_keys_only();
    CHECK(presses.count() == 1);

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
