// The keyboard and the shared controls (src/ui/controls): where Tab reaches,
// what presses a control, and the operator window, whose plain keys work the
// live output whatever was clicked last.

#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "rundown_adds.hpp"
#include "test_qml.hpp"
#include "timers_controller.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAccessible>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

#include <seventhslide/session/session.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace {

using seventhslide::test::activate;
using seventhslide::test::MemoryFacade;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::in_view;
using seventhslide::test::is_qml_type;
using seventhslide::test::item;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::need;
using seventhslide::test::need_qml_object;
using seventhslide::test::OperatorUi;
using seventhslide::test::point_in;
using seventhslide::test::program_well;
using seventhslide::test::QmlScene;
using seventhslide::test::row_of;
using seventhslide::test::text_input_in;
using seventhslide::test::type_text;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_named;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using seventhslide::test::works_its_menu;

/// The window ``qml`` makes, shown and active. QtQuick and the app's own types
/// (as Ui) are imported for it.
QQuickWindow* show(QmlScene& scene, const char* qml)
{
    auto* window =
        scene.create_window(QByteArray("import QtQuick\nimport SeventhSlide as Ui\n") + qml);
    window->show();
    activate(window);
    laid_out(window);
    return window;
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

/// Press ``key``, and give what is focused after it.
std::string focused_after(QQuickWindow* window, Qt::Key key)
{
    QTest::keyClick(window, key);
    return focused(window);
}

/// What a screen reader is told of ``control``.
QAccessibleInterface* said(QQuickItem* control)
{
    auto* said = QAccessible::queryAccessibleInterface(control);
    INFO(control->objectName().toStdString());
    REQUIRE(said != nullptr);
    return said;
}

std::string name_of(QQuickItem* control)
{
    return said(control)->text(QAccessible::Name).toStdString();
}

std::string description_of(QQuickItem* control)
{
    return said(control)->text(QAccessible::Description).toStdString();
}

/// What a screen reader is told of the first visible item under ``root`` that is
/// called ``name`` and is not plain text, which is only the words drawn on it.
/// The test fails when there is none.
QAccessibleInterface* accessible_named(QQuickItem* root, const char* name)
{
    for (QQuickItem* item : visible_items_of(root, "QQuickItem")) {
        if (auto* told = QAccessible::queryAccessibleInterface(item);
            told != nullptr && told->text(QAccessible::Name) == QLatin1StringView(name)
            && told->role() != QAccessible::StaticText) {
            return told;
        }
    }
    FAIL("nothing is called " << name);
    return nullptr;
}

/// Press ``control`` as a screen reader does.
void press_said(QQuickItem* control)
{
    auto* actions = need(said(control)->actionInterface());
    actions->doAction(QAccessibleActionInterface::pressAction());
}

}  // namespace

TEST_CASE("Tab reaches a button, and Space, Return or Enter presses it", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 300; height: 200
    property int passed: 0
    Column {
        Keys.onReturnPressed: ++win.passed
        Ui.AppButton { objectName: "first"; label: "First" }
        Ui.AppButton { objectName: "off"; label: "Off"; enabled: false }
        Ui.IconPickerButton { objectName: "icons"; icons: ["music"]; current: "music" }
        Ui.AppButton { objectName: "last"; label: "Last"; primary: true }
    }
}
)QML");
    auto* first = item(window, "first");
    auto* last = item(window, "last");
    const QSignalSpy presses(first, SIGNAL(clicked()));

    CHECK(focused_after(window, Qt::Key_Tab) == "first");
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
    CHECK(window->property("passed").toInt() == 1);

    // One that is off is passed over.
    CHECK(focused_after(window, Qt::Key_Tab) == "icons");
    CHECK_FALSE(ringed(first));
    CHECK(focused_after(window, Qt::Key_Tab) == "last");
    CHECK(ringed(last));
    CHECK(focused_after(window, Qt::Key_Backtab) == "icons");
}

TEST_CASE("A key held down presses a button once, as it is let go", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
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
Window {
    width: 600; height: 400
    Ui.WindowShell { objectName: "shell"; anchors.fill: parent; title: "Window" }
}
)QML");
    const QSignalSpy accepted(item(window, "shell"), SIGNAL(accepted()));
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Tab);
    auto* save = need(window->activeFocusItem());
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
    call(field, "focusInput");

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
Window {
    width: 400; height: 100
    Ui.FooterButtons { objectName: "footer"; cancelName: "cancel"; acceptName: "accept" }
}
)QML");
    const QSignalSpy accepted(item(window, "footer"), SIGNAL(accepted()));
    const QSignalSpy canceled(item(window, "footer"), SIGNAL(canceled()));
    CHECK(centre_of(item(window, "cancel")).x() < centre_of(item(window, "accept")).x());
    CHECK(focused_after(window, Qt::Key_Tab) == "cancel");
    CHECK(focused_after(window, Qt::Key_Tab) == "accept");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(accepted.count() == 1);
    CHECK(canceled.count() == 0);
}

TEST_CASE("What Tab comes to is scrolled into view, a button or a field", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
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
        INFO("at " << name);
        CHECK(focused_after(window, Qt::Key_Tab) == name);
        auto* at = need(window->activeFocusItem());
        const auto top = at->mapToItem(page, QPointF(0, 0)).y();
        CHECK(top >= 0);
        CHECK(top + at->height() <= page->height());
    }
}

TEST_CASE("Tab stays in the card on top, and a card opens with nothing in it ready to press", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    width: 600; height: 400
    Ui.AppButton { objectName: "underneath"; label: "Underneath" }
    Ui.ModalWindow {
        objectName: "sheet"
        Column {
            Ui.DialogField { objectName: "sheetField"; width: 100 }
            Ui.AppButton { objectName: "sheetButton"; label: "In the window" }
        }
    }
    Ui.AppDialog {
        objectName: "card"
        danger: true
        acceptLabel: "Delete"
        Ui.DialogField { objectName: "cardField"; width: 100 }
    }
}
)QML");
    auto* sheet = item(window, "sheet");
    auto* card = item(window, "card");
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

TEST_CASE("A card that saves waits with what was typed while a sync holds the library", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 600; height: 400
    property bool libraryHeld: false
    Binding { target: Ui.Modals; property: "libraryHeld"; value: win.libraryHeld }
    Ui.AppPromptDialog { objectName: "saving" }
    Ui.AppDialog { objectName: "asking"; acceptLabel: "Go" }
}
)QML");
    const QString busy = QStringLiteral("The library is busy with another change. Try again in a moment.");
    auto* saving = item(window, "saving");
    const QSignalSpy saved(saving, SIGNAL(accepted()));
    REQUIRE(saving->setProperty("open", true));
    QCoreApplication::processEvents();
    laid_out(window);
    REQUIRE(text_input_in(saving)->hasActiveFocus());
    type_text(window, QStringLiteral("doxology"));
    CHECK(visible_text_under(window->contentItem(), busy) == nullptr);

    REQUIRE(window->setProperty("libraryHeld", true));
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(saved.isEmpty());
    CHECK(saving->property("open").toBool());
    CHECK(visible_text_under(window->contentItem(), busy) != nullptr);

    REQUIRE(window->setProperty("libraryHeld", false));
    CHECK(visible_text_under(window->contentItem(), busy) == nullptr);
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(saved.count() == 1);
    CHECK(saving->property("value").toString() == QStringLiteral("doxology"));

    // One that saves nothing goes on.
    REQUIRE(window->setProperty("libraryHeld", true));
    auto* asking = item(window, "asking");
    const QSignalSpy accepted(asking, SIGNAL(accepted()));
    REQUIRE(asking->setProperty("open", true));
    laid_out(window);
    REQUIRE(QMetaObject::invokeMethod(asking, "submit"));
    CHECK(accepted.count() == 1);
}

TEST_CASE("Escape closes the dialog on top and no other", "[ui][keyboard]")
{
    // Each is declared before those it opens over: the dialog opened last is on
    // top, not the one made last.
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    width: 600; height: 400
    TextInput { objectName: "caller"; focus: true }
    Ui.AppDialog {
        objectName: "refusing"
        property bool refuses: true
        function close() { open = refuses }
    }
    Ui.AppDialog {
        objectName: "last"
        Ui.OptionField {
            objectName: "field"
            options: [{ value: 0, label: "One" }, { value: 1, label: "Two" }]
            value: 0
        }
    }
    Ui.AppPromptDialog { objectName: "first" }
    Ui.ModalWindow { objectName: "sheet" }
}
)QML");
    auto* first = item(window, "first");
    auto* last = item(window, "last");
    const auto is_open = [](QQuickItem* dialog) { return dialog->property("open").toBool(); };
    const auto open = [&](QQuickItem* dialog) {
        REQUIRE(dialog->setProperty("open", true));
        // The keys go to a dialog once what opened it is done.
        QCoreApplication::processEvents();
        laid_out(window);
    };
    REQUIRE(focused(window) == "caller");
    open(first);
    REQUIRE(focused(window) == "first");
    REQUIRE(text_input_in(first)->hasActiveFocus());
    open(last);
    REQUIRE(focused(window) == "last");

    SECTION("one after the other, each handing the keys back")
    {
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(last));
        CHECK(is_open(first));
        CHECK(text_input_in(first)->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(first));
        CHECK(focused(window) == "caller");
    }
    SECTION("the one a click outside reaches")
    {
        click(window, QPoint(5, 5));
        CHECK_FALSE(is_open(last));
        CHECK(is_open(first));
    }
    SECTION("a menu open in it before it")
    {
        auto* field = item(window, "field");
        REQUIRE(QMetaObject::invokeMethod(field, "clicked"));
        REQUIRE(field->property("open").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(field->property("open").toBool());
        CHECK(is_open(last));
        CHECK(is_open(first));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(last));
        CHECK(is_open(first));
    }
    SECTION("not a window opened under it")
    {
        auto* sheet = item(window, "sheet");
        open(sheet);
        // Tab reaches the dialog on top as well.
        CHECK(item(window, "field")->property("activeFocusOnTab").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(last));
        CHECK(is_open(first));
        CHECK(is_open(sheet));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(first));
        CHECK(is_open(sheet));
    }
    SECTION("none, while the one on top will not close")
    {
        auto* refusing = item(window, "refusing");
        open(refusing);
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK(is_open(refusing));
        CHECK(is_open(last));
        CHECK(is_open(first));
        REQUIRE(refusing->setProperty("refuses", false));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open(refusing));
        CHECK(is_open(last));
    }
}

TEST_CASE("A menu is worked from the keyboard, past what cannot be picked", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 400
    property alias menu: menu
    property string picked: ""
    Ui.AppButton {
        id: opener
        objectName: "opener"
        label: "Menu"
        onClicked: menu.openAt()
    }
    Ui.AppMenu {
        id: menu
        anchorItem: opener
        Ui.MenuHeading { text: "Heading" }
        Ui.MenuItemRow { objectName: "gone"; visible: false; label: "Gone" }
        Ui.MenuItemRow { objectName: "one"; label: "One"; onTriggered: win.picked = "one" }
        Ui.MenuRule {}
        Ui.MenuItemRow { objectName: "off"; enabled: false; label: "Off" }
        Column {
            width: parent ? parent.width : 0
            Repeater {
                model: ["two", "three"]
                Ui.MenuItemRow {
                    required property string modelData
                    objectName: modelData
                    label: modelData
                    onTriggered: { menu.close(); win.picked = modelData }
                }
            }
        }
    }
}
)QML");
    auto* menu = need(window->property("menu").value<QObject*>());
    const auto open = [&] {
        QTest::keyClick(window, Qt::Key_Space);
        REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
    };
    const auto picked = [&] { return window->property("picked").toString().toStdString(); };
    REQUIRE(focused_after(window, Qt::Key_Tab) == "opener");
    open();

    // On no row until a key puts it there: the key that opened it picks none.
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(picked().empty());
    CHECK(focused_after(window, Qt::Key_Down) == "one");
    CHECK(focused_after(window, Qt::Key_Down) == "two");
    CHECK(focused_after(window, Qt::Key_Down) == "three");
    CHECK(focused_after(window, Qt::Key_Down) == "three");
    CHECK(focused_after(window, Qt::Key_Home) == "one");
    CHECK(focused_after(window, Qt::Key_Up) == "one");
    CHECK(focused_after(window, Qt::Key_End) == "three");
    CHECK(focused_after(window, Qt::Key_Up) == "two");
    CHECK(focused_after(window, Qt::Key_Tab) == "two");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(picked() == "two");
    REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 5000));
    CHECK(focused(window) == "opener");

    // Opened again it starts afresh; Escape closes it, picking nothing.
    open();
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(picked() == "two");
    CHECK(focused_after(window, Qt::Key_Up) == "three");
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 5000));
    CHECK(picked() == "two");
    CHECK(focused(window) == "opener");
}

TEST_CASE("The keys stay at their place in a checklist whose rows a tick makes again", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 400
    property var ids: []
    Ui.ChecklistField {
        objectName: "field"
        width: 200
        // A new list each time, so every row is made again.
        model: win.ids.length >= 0 ? ["a", "b", "c"].map(id => ({ id: id, label: id, icon: "", locked: false }))
                                   : []
        checkedIds: win.ids
        onToggled: id => win.ids = win.ids.concat([id])
    }
}
)QML");
    auto* field = item(window, "field");
    click(window, centre_of(field));
    REQUIRE(QTest::qWaitFor([&] { return field->property("open").toBool(); }, 5000));
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Down);
    for (const int ticked : {1, 2}) {
        QTest::keyClick(window, Qt::Key_Space);
        REQUIRE(window->property("ids").toList().size() == ticked);
        CHECK(window->property("ids").toList().constLast().toString() == QStringLiteral("b"));
        REQUIRE(QTest::qWaitFor([&] { return is_qml_type(window->activeFocusItem(), "MenuItemRow"); }));
    }
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(window->property("ids").toList().constLast().toString() == QStringLiteral("c"));
}

TEST_CASE("A field's dropdown is worked from the keyboard, and a long one scrolls to the row the keys are on",
          "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 300
    property var value: 0
    Ui.OptionField {
        objectName: "field"
        options: Array.from({ length: 40 }, (_, i) => ({ value: i, label: "Option " + i }))
        value: win.value
        onPicked: value => win.value = value
    }
}
)QML");
    auto* field = item(window, "field");
    REQUIRE(focused_after(window, Qt::Key_Tab) == "field");
    CHECK(ringed(field));
    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(QTest::qWaitFor([&] { return field->property("open").toBool(); }, 5000));
    QTest::keyClick(window, Qt::Key_End);
    auto* row = window->activeFocusItem();
    REQUIRE(is_qml_type(row, "MenuItemRow"));
    const auto top = row->mapToScene(QPointF(0, 0)).y();
    CHECK(top >= 0);
    CHECK(top + row->height() <= window->height());
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(window->property("value").toInt() == 39);
    REQUIRE(QTest::qWaitFor([&] { return field->hasActiveFocus(); }, 5000));
    CHECK_FALSE(field->property("open").toBool());
    CHECK(ringed(field));
}

TEST_CASE("A long list of options is searched and picked from by the keyboard", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 600
    property var value: 120
    property int picks: 0
    Ui.SearchOptionField {
        objectName: "field"
        noMatchText: "No options match"
        options: [{ value: "", label: "None" }].concat(
                     Array.from({ length: 200 }, (_, i) => ({ value: i, label: "Option " + i })))
        value: win.value
        onPicked: value => { win.value = value; ++win.picks }
    }
}
)QML");
    auto* field = item(window, "field");
    const auto is_open = [&] { return field->property("open").toBool(); };
    const auto value = [&] { return window->property("value").toString().toStdString(); };
    const auto rows = [&] { return visible_qml_items_of(window->contentItem(), "MenuItemRow"); };
    /// The row the keys are on is in sight, and says ``label``.
    const auto lit = [&](const char* label) {
        return QTest::qWaitFor([&] {
            laid_out(window);  // The list lets rows go as it is laid out.
            return std::ranges::any_of(rows(), [&](QQuickItem* row) {
                return row->property("current").toBool() && row->property("label").toString() == QLatin1String(label)
                       && in_view(row, centre_of(row));
            });
        }, 5000);
    };
    const auto key = [&](Qt::Key k) { QTest::keyClick(window, k); };

    // It opens on the choice, a short list whatever its length.
    key(Qt::Key_Tab);
    key(Qt::Key_Down);
    REQUIRE(is_open());
    REQUIRE(lit("Option 120"));
    // Its name is selected in the field, for typing to replace.
    CHECK(window->activeFocusItem()->property("selectedText").toString() == QStringLiteral("Option 120"));
    const auto list_height = [&] { return rows().front()->parentItem()->parentItem()->height(); };
    CHECK(list_height() < 320);

    // Return with nothing asked for changes nothing.
    key(Qt::Key_Return);
    CHECK_FALSE(is_open());
    CHECK(window->property("picks").toInt() == 0);
    CHECK(focused(window) == "field");

    key(Qt::Key_Down);
    key(Qt::Key_Down);
    CHECK(lit("Option 121"));
    key(Qt::Key_PageDown);
    CHECK(lit("Option 132"));
    key(Qt::Key_Up);
    key(Qt::Key_Return);
    CHECK(value() == "131");

    // A search starts the keys on its first match, and the list is as tall as what it leaves.
    key(Qt::Key_Down);
    type_text(window, QStringLiteral("option 19"));
    CHECK(lit("Option 19"));
    type_text(window, QStringLiteral("7"));
    REQUIRE(lit("Option 197"));
    CHECK(rows().size() == 1);
    CHECK(list_height() == rows().front()->height());
    key(Qt::Key_Return);
    CHECK(value() == "197");

    // An empty value is a choice as any other.
    key(Qt::Key_Down);
    type_text(window, QStringLiteral("none"));
    key(Qt::Key_Return);
    CHECK(value().empty());
    CHECK(window->property("picks").toInt() == 3);

    // Nothing found: nothing to pick. Escape closes only the menu.
    key(Qt::Key_Down);
    type_text(window, QStringLiteral("zebra"));
    CHECK(visible_text_under(window->contentItem(), QStringLiteral("No options match")) != nullptr);
    key(Qt::Key_Return);
    CHECK(is_open());
    // A click where it is typed is the caret's; one on the rest of the field closes the menu.
    click(window, point_in(field, QPointF(20, field->height() / 2)));
    CHECK(is_open());
    click(window, point_in(field, QPointF(field->width() - 12, field->height() / 2)));
    CHECK_FALSE(is_open());
    CHECK(focused(window) == "field");
    key(Qt::Key_Down);
    key(Qt::Key_Escape);
    CHECK_FALSE(is_open());
    CHECK(focused(window) == "field");

    // A value that is none of the options shows, and Return leaves it.
    window->setProperty("value", QStringLiteral("gone"));
    CHECK(field->property("text").toString() == QStringLiteral("gone"));
    key(Qt::Key_Down);
    REQUIRE(is_open());
    key(Qt::Key_Return);
    CHECK_FALSE(is_open());
    CHECK(value() == "gone");
    CHECK(window->property("picks").toInt() == 3);
}

TEST_CASE("A long list closed in a dialog leaves the keys to the dialog", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 600
    property int escapes: 0
    FocusScope {
        objectName: "dialog"
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: ++win.escapes
        Ui.SearchOptionField {
            objectName: "field"
            options: [{ value: 0, label: "None" }]
            value: 0
        }
    }
}
)QML");
    auto* field = item(window, "field");
    REQUIRE(focused(window) == "dialog");
    REQUIRE(QMetaObject::invokeMethod(field, "clicked"));
    REQUIRE(focused(window) == "field");
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK_FALSE(field->property("open").toBool());
    CHECK(window->property("escapes").toInt() == 0);
    CHECK(focused(window) == "dialog");
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK(window->property("escapes").toInt() == 1);
}

TEST_CASE("A long list over its field stays by it as a search shortens it", "[ui][keyboard][menu]")
{
    // The field near the foot of the window; and in the middle of one with
    // room for the whole menu on neither side.
    const std::pair<int, int> at_y = GENERATE(std::pair{600, 540}, std::pair{400, 200});
    const int height = at_y.first;
    const int field_y = at_y.second;
    CAPTURE(height, field_y);
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    width: 400; height: 600
    Ui.SearchOptionField {
        objectName: "field"
        options: Array.from({ length: 200 }, (_, i) => ({ value: i, label: "Option " + i }))
        value: 120
    }
}
)QML");
    window->setHeight(height);
    auto* field = item(window, "field");
    field->setY(field_y);
    laid_out(window);
    REQUIRE(QTest::qWaitFor([&] { return window->contentItem()->height() == height; }, 5000));
    REQUIRE(QMetaObject::invokeMethod(field, "clicked"));
    const auto foot = [&] {
        laid_out(window);
        const auto all = visible_qml_items_of(window->contentItem(), "MenuItemRow");
        REQUIRE_FALSE(all.empty());
        auto* list = all.front()->parentItem()->parentItem();
        return list->mapToScene(QPointF(0, list->height())).y();
    };
    const auto rows = [&] {
        laid_out(window);  // The list lets rows go as it is laid out.
        const auto all = visible_qml_items_of(window->contentItem(), "MenuItemRow");
        return std::ranges::count_if(all, [](QQuickItem* row) { return in_view(row, centre_of(row)); });
    };
    REQUIRE(QTest::qWaitFor([&] { return rows() > 1; }, 5000));
    const double at = foot();
    CHECK(at < field->y());
    CHECK(at > field->y() - 16);
    type_text(window, QStringLiteral("197"));
    REQUIRE(QTest::qWaitFor([&] { return rows() == 1; }, 5000));
    QTest::qWait(0);  // The menu is placed again after the change.
    CHECK(foot() == at);
}

TEST_CASE("An icon grid is moved about in by its rows and columns", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 400
    property string current: "music"
    Ui.IconPickerButton {
        objectName: "picker"
        icons: ["music", "image", "video", "display", "tag", "check", "plus", "edit"]
        current: win.current
        onPicked: id => win.current = id
    }
}
)QML");
    auto* picker = item(window, "picker");
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(QTest::qWaitFor([&] { return picker->property("menuOpen").toBool(); }, 5000));
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Right);
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(window->property("current").toString() == QStringLiteral("edit"));
    REQUIRE(QTest::qWaitFor([&] { return !picker->property("menuOpen").toBool(); }, 5000));
    CHECK(focused(window) == "picker");
}

TEST_CASE("Backspace in a tag filter's empty search drops the last tag picked", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 400
    property var picked: ["Advent", "Youth"]
    property alias menu: menu
    Item { id: anchor; width: 40; height: 20 }
    Ui.TagFilterMenu {
        id: menu
        anchorItem: anchor
        tags: ["Advent", "Lent", "Youth"].map(name => ({ name: name, count: 1 }))
        picked: win.picked
        onToggled: name => win.picked = win.picked.filter(n => n !== name)
    }
}
)QML");
    auto* menu = need(window->property("menu").value<QObject*>());
    const auto picked = [&] { return window->property("picked").toStringList(); };
    call(menu, "toggle");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
    REQUIRE(menu->property("searchFocused").toBool());

    // A letter typed is erased first.
    QTest::keyClick(window, Qt::Key_L);
    QTest::keyClick(window, Qt::Key_Backspace);
    CHECK(picked().size() == 2);
    QTest::keyClick(window, Qt::Key_Backspace);
    CHECK(picked() == QStringList{QStringLiteral("Advent")});
}

TEST_CASE("Tab stays on a field and on a button in an open menu", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    width: 400; height: 400
    property alias menu: menu
    Ui.DialogField { id: under; width: 100 }
    Ui.AppMenu {
        id: menu
        anchorItem: under
        Ui.DialogField { objectName: "field"; width: 100 }
        Ui.AppButton { objectName: "button"; label: "Button" }
    }
}
)QML");
    auto* menu = need(window->property("menu").value<QObject*>());
    call(menu, "openAt");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
    for (const char* name : {"field", "button"}) {
        auto* control = item(window, name);
        (std::string_view(name) == "field" ? text_input_in(control) : control)->forceActiveFocus();
        REQUIRE(focused(window) == name);
        CHECK(focused_after(window, Qt::Key_Tab) == name);
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        CHECK(focused(window) == name);
    }
}

TEST_CASE("A segmented control stood on end is chosen in with Up and Down", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 200; height: 200
    property int segment: 0
    Ui.SegmentedControl {
        objectName: "kind"
        vertical: true
        width: 52; height: 62
        options: ["In", "Show", "Out"]
        current: win.segment
        onChosen: index => win.segment = index
    }
}
)QML");
    auto* kind = item(window, "kind");
    const auto after = [&](Qt::Key key) {
        QTest::keyClick(window, key);
        return window->property("segment").toInt();
    };
    REQUIRE(focused_after(window, Qt::Key_Tab) == "kind");
    CHECK(after(Qt::Key_Down) == 1);
    CHECK(after(Qt::Key_Right) == 1);
    CHECK(after(Qt::Key_Down) == 2);
    CHECK(after(Qt::Key_Down) == 2);
    CHECK(after(Qt::Key_Up) == 1);
    QTest::mouseClick(window, Qt::LeftButton, {}, kind->mapToScene(QPointF(26, 51)).toPoint());
    CHECK(window->property("segment").toInt() == 2);
}

TEST_CASE("Switches, segments and dropdowns are named by their row and worked from the keyboard", "[ui][keyboard]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 500; height: 400
    property bool on: false
    property int segment: 0
    property int opened: 0
    Column {
        width: 500
        Ui.FormRow {
            label: "Sound"
            Ui.ToggleSwitch { objectName: "sound"; checked: win.on; onToggled: win.on = !win.on }
        }
        Ui.ToggleSwitch { objectName: "offSwitch"; accessibleName: "Off"; enabled: false; checked: true }
        Ui.FormRow {
            label: "View"
            Ui.SegmentedControl {
                objectName: "view"
                options: ["List", "Grid", "Table"]
                current: win.segment
                onChosen: index => win.segment = index
            }
        }
        Ui.FormRow {
            label: "Output"
            Ui.DropdownField { objectName: "output"; text: "Stage"; detail: "16:9"; onClicked: ++win.opened }
        }
        Ui.DropdownField { objectName: "fixed"; text: "Only one"; pickable: false }
        Ui.DropdownField { objectName: "bare"; text: "Nothing else"; onClicked: ++win.opened }
    }
}
)QML");
    auto* sound = item(window, "sound");
    auto* view = item(window, "view");
    auto* output = item(window, "output");

    CHECK(said(sound)->role() == QAccessible::CheckBox);
    CHECK(name_of(sound) == "Sound");
    CHECK(said(sound)->state().checkable);
    CHECK_FALSE(said(sound)->state().checked);
    CHECK(said(sound)->state().focusable);
    CHECK(said(item(window, "offSwitch"))->state().disabled);
    CHECK(said(item(window, "offSwitch"))->state().checked);
    CHECK(said(view)->role() == QAccessible::Grouping);
    CHECK(name_of(view) == "View");
    CHECK(description_of(view) == "List");
    CHECK(said(output)->role() == QAccessible::ComboBox);
    CHECK(name_of(output) == "Output");
    CHECK(description_of(output) == "Stage, 16:9");
    CHECK(name_of(item(window, "bare")) == "Nothing else");
    CHECK(said(item(window, "fixed"))->role() == QAccessible::StaticText);

    // A click works each, and gives none the keyboard.
    auto* before = window->activeFocusItem();
    click(window, centre_of(sound));
    CHECK(window->property("on").toBool());
    CHECK(said(sound)->state().checked);
    click(window, centre_of(view));
    CHECK(window->property("segment").toInt() == 1);
    CHECK(description_of(view) == "Grid");
    click(window, centre_of(output));
    CHECK(window->property("opened").toInt() == 1);
    CHECK(window->activeFocusItem() == before);

    CHECK(focused_after(window, Qt::Key_Tab) == "sound");
    CHECK(ringed(sound));
    QTest::keyClick(window, Qt::Key_Space);
    CHECK_FALSE(window->property("on").toBool());

    CHECK(focused_after(window, Qt::Key_Tab) == "view");
    CHECK(ringed(view));
    for (const int segment : {2, 2}) {
        CHECK(focused_after(window, Qt::Key_Right) == "view");
        CHECK(window->property("segment").toInt() == segment);
    }
    for (const int segment : {1, 0, 0}) {
        CHECK(focused_after(window, Qt::Key_Left) == "view");
        CHECK(window->property("segment").toInt() == segment);
    }

    CHECK(focused_after(window, Qt::Key_Tab) == "output");
    CHECK(ringed(output));
    QTest::keyClick(window, Qt::Key_Down);
    CHECK(window->property("opened").toInt() == 2);
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(window->property("opened").toInt() == 3);
    CHECK(focused_after(window, Qt::Key_Tab) == "bare");

    press_said(sound);
    CHECK(window->property("on").toBool());
    press_said(output);
    CHECK(window->property("opened").toInt() == 4);
    auto* table = accessible_named(view, "Table");
    REQUIRE(table->role() == QAccessible::RadioButton);
    table->actionInterface()->doAction(QAccessibleActionInterface::toggleAction());
    CHECK(window->property("segment").toInt() == 2);
}

TEST_CASE("Tab comes to a list once, and the keys move between its rows and their switches", "[ui][keyboard][rows]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 400; height: 400
    property var on: []
    property int picked: 1
    property int returns: 0
    Column {
        width: 400
        Keys.onReturnPressed: ++win.returns
        Ui.AppButton { objectName: "before"; label: "Before" }
        Ui.WellList {
            objectName: "list"
            width: 300; height: 110
            // A new list each time, so every row is made again.
            model: Array.from({ length: 40 }, (_, i) => ({ name: "Name " + i, on: win.on.includes(i) }))
            delegate: Ui.TableRow {
                id: row
                required property int index
                required property var modelData
                objectName: "row" + row.index
                selected: win.picked === row.index
                onClicked: win.picked = row.index
                Ui.TableTextCell { width: 40; centered: true; text: "#" + row.index }
                Ui.TableTextCell { width: 100; text: row.modelData.name }
                Ui.ToggleSwitch {
                    objectName: "switch" + row.index
                    checked: row.modelData.on
                    onToggled: win.on = row.modelData.on ? win.on.filter(i => i !== row.index)
                                                         : win.on.concat([row.index])
                }
            }
        }
        Ui.AppButton { objectName: "after"; label: "After" }
    }
}
)QML");
    auto* list = item(window, "list");
    const auto on = [&] { return window->property("on").toList(); };

    CHECK(focused_after(window, Qt::Key_Tab) == "before");
    CHECK(focused_after(window, Qt::Key_Tab) == "row1");
    auto* row = window->activeFocusItem();
    CHECK(ringed(row));
    CHECK(said(row)->role() == QAccessible::ListItem);
    CHECK(name_of(row) == "Name 1");
    CHECK(said(row)->state().selected);
    CHECK(focused_after(window, Qt::Key_Tab) == "switch1");
    CHECK(name_of(window->activeFocusItem()) == "Name 1");

    // The switch remakes the rows, and the keys are on it again each time.
    for (const int count : {1, 0, 1}) {
        QTest::keyClick(window, Qt::Key_Space);
        REQUIRE(on().size() == count);
        REQUIRE(QTest::qWaitFor([&] { return focused(window) == "switch1"; }, 5000));
        CHECK(ringed(window->activeFocusItem()));
    }
    CHECK(focused_after(window, Qt::Key_Down) == "switch2");
    CHECK(focused_after(window, Qt::Key_Tab) == "after");
    CHECK(focused_after(window, Qt::Key_Backtab) == "row1");
    CHECK(focused_after(window, Qt::Key_Backtab) == "before");
    CHECK(focused_after(window, Qt::Key_Tab) == "row1");

    // Space is the click; Return goes on to the window.
    CHECK(focused_after(window, Qt::Key_Up) == "row0");
    CHECK(focused_after(window, Qt::Key_Up) == "row0");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(window->property("picked").toInt() == 0);
    CHECK(focused(window) == "row0");
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(window->property("returns").toInt() == 1);

    // The ends, each in sight, and Tab out from a row far down.
    CHECK(focused_after(window, Qt::Key_End) == "row39");
    row = window->activeFocusItem();
    const auto y = row->mapToItem(list, QPointF(0, 0)).y();
    CHECK(y >= 0);
    CHECK(y + row->height() <= list->height());
    CHECK(focused_after(window, Qt::Key_Down) == "row39");
    CHECK(focused_after(window, Qt::Key_Tab) == "switch39");
    QTest::keyClick(window, Qt::Key_Space);
    REQUIRE(on().size() == 2);
    REQUIRE(QTest::qWaitFor([&] { return focused(window) == "switch39"; }, 5000));
    CHECK(focused_after(window, Qt::Key_Tab) == "after");
    // The row picked is out of sight: the one the keys were on.
    CHECK(focused_after(window, Qt::Key_Backtab) == "row39");
    CHECK(focused_after(window, Qt::Key_Home) == "row0");

    // Taken away by the wheel, the row does not pull the list back to it; the
    // arrows go on from it.
    const auto scroll_away = [&] {
        const QPointer<QQuickItem> gone = window->activeFocusItem();
        REQUIRE(list->setProperty("contentY", 900));
        REQUIRE(QTest::qWaitFor([&] { return gone.isNull(); }, 5000));
        laid_out(window);
        QCoreApplication::processEvents();
        CHECK(list->property("contentY").toReal() == 900);
    };
    CHECK(focused_after(window, Qt::Key_Down) == "row1");
    scroll_away();
    CHECK(focused_after(window, Qt::Key_Down) == "row2");
    // The first, which the view keeps made.
    CHECK(focused_after(window, Qt::Key_Home) == "row0");
    REQUIRE(list->setProperty("contentY", 900));
    laid_out(window);
    CHECK(focused_after(window, Qt::Key_Down) == "row1");
    scroll_away();

    // A row clicked shows no outline; a key goes on from it.
    click(window, list->mapToScene(QPointF(40, 55)).toPoint());
    const int clicked = window->property("picked").toInt();
    REQUIRE(clicked > 5);
    CHECK(focused(window) == "row" + std::to_string(clicked));
    CHECK_FALSE(window->activeFocusItem()->activeFocusOnTab());
    CHECK(focused_after(window, Qt::Key_Up) == "row" + std::to_string(clicked - 1));
    CHECK(ringed(window->activeFocusItem()));

    // Nor does any other show one when the rows are made again after a click.
    click(window, list->mapToScene(QPointF(40, 55)).toPoint());
    REQUIRE(visible_qml_items_of(window->contentItem(), "FocusRing").empty());
    REQUIRE(window->setProperty("on", QVariantList{3}));
    laid_out(window);
    QCoreApplication::processEvents();
    CHECK(visible_qml_items_of(window->contentItem(), "FocusRing").empty());
}

TEST_CASE("A ribbon control's menu is worked by the mouse and from the keyboard", "[ui][keyboard][menu]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
Window {
    id: win
    width: 500; height: 400
    property string picked: ""
    readonly property var options: ["a", "b", "c"].map(id => ({ value: id, label: "Option " + id }))
    Column {
        Ui.RibbonDropdown {
            objectName: "dropdown"
            options: win.options
            value: "b"
            onPicked: value => win.picked = value
        }
        Ui.RibbonChoice {
            objectName: "choice"
            icon: "columns"
            options: win.options
            value: "b"
            onPicked: value => win.picked = value
        }
        Ui.RibbonMenuButton {
            objectName: "button"
            label: "Align"
            onClicked: toggleMenu()
            Ui.MenuItemRow { label: "Option a"; onTriggered: win.picked = "a" }
            Ui.MenuItemRow { label: "Option c"; onTriggered: win.picked = "c" }
        }
        // Its icon picks this one; only its arrow opens the menu.
        Ui.RibbonChoice {
            objectName: "split"
            icon: "bullets"
            options: win.options
            defaultValue: "a"
            onPicked: value => win.picked = value
        }
    }
}
)QML");
    const auto picked = [&] { return window->property("picked").toString().toStdString(); };

    for (const char* name : {"dropdown", "choice", "button"}) {
        INFO(name);
        auto* control = item(window, name);
        const auto is_open = [menu = need_qml_object(control, "AppMenu")] {
            return menu->property("visible").toBool();
        };
        // The dropdown's field, or the button itself, has the keys.
        REQUIRE(focused_after(window, Qt::Key_Tab) == name);
        QQuickItem* const face = window->activeFocusItem();
        works_its_menu(window, face, is_open);

        // Down opens it too, and Return picks: that closes it.
        REQUIRE(window->setProperty("picked", QString()));
        QTest::keyClick(window, Qt::Key_Down);
        CHECK(is_open());
        // A button stays lit while its menu is open.
        if (std::string_view(name) != "dropdown") {
            CHECK(control->property("menuOpen").toBool());
        }
        QTest::keyClick(window, Qt::Key_End);
        QTest::keyClick(window, Qt::Key_Return);
        CHECK(picked() == "c");
        CHECK_FALSE(is_open());
        if (std::string_view(name) != "dropdown") {
            CHECK_FALSE(control->property("menuOpen").toBool());
        }
        CHECK(face->hasActiveFocus());

        // Hidden, it takes its menu with it, and comes back with it closed.
        click(window, centre_of(face));
        CHECK(is_open());
        control->setVisible(false);
        CHECK_FALSE(is_open());
        control->setVisible(true);
        laid_out(window);
        CHECK_FALSE(is_open());
        face->forceActiveFocus(Qt::TabFocusReason);
    }

    auto* split = item(window, "split");
    QObject* split_menu = need_qml_object(split, "AppMenu");
    click(window, seventhslide::test::point_in(split, QPointF(5, 5)));
    CHECK(picked() == "a");
    CHECK_FALSE(split_menu->property("visible").toBool());
    const auto arrow = seventhslide::test::point_in(split, [](QSizeF size) {
        return QPointF(size.width() - 5, size.height() / 2);
    });
    click(window, arrow);
    CHECK(split_menu->property("visible").toBool());
    click(window, arrow);
    CHECK_FALSE(split_menu->property("visible").toBool());
}

TEST_CASE("Rows to tick, a window's pages, a sorted column and a tag say what they are", "[ui][keyboard][rows]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick.Layouts
Window {
    id: win
    width: 700; height: 600
    property string page: "one"
    Ui.WindowShell {
        id: shell
        anchors.fill: parent
        title: "Window"
        closeOnly: true
        pages: [{ id: "one", label: "One", icon: "list" },
                { id: "two", label: "Two", icon: "tv" }]
        page: win.page
        // The keys come off the page left, as in the Output window.
        onPageActivated: id => {
            shell.forceActiveFocus()
            win.page = id
        }
        ColumnLayout {
            anchors.fill: parent
            Ui.TickList {
                objectName: "ticks"
                rows: [{ key: 0, tickable: true, title: "Song 0" }, { key: 1, tickable: false, title: "Song 1" },
                       { key: 2, tickable: true, title: "Song 2" }]
                title: "Songs"
            }
            Ui.GroupDisclosureRow {
                objectName: "more"
                label: "Advanced"
                onClicked: open = !open
            }
            Ui.TableColumnHead {
                objectName: "head"
                property int clicks: 0
                label: "Date"
                sortable: true
                sorted: true
                onClicked: ++clicks
            }
            Ui.TagChip { objectName: "chip"; text: "easter" }
            Ui.PanelTabStrip {
                objectName: "strip"
                titles: ["Songs", "Bibles"]
                currentIndex: 1
                Layout.preferredWidth: 300
            }
        }
    }
}
)QML");
    const auto focus = [&] { return window->activeFocusItem(); };
    const auto chosen = [&] {
        return item(window, "ticks")->property("chosen").toList().size();
    };

    // The pages.
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(said(focus())->role() == QAccessible::PageTab);
    CHECK(name_of(focus()) == "One");
    CHECK(said(focus())->state().selected);
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(name_of(focus()) == "Two");
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(window->property("page").toString() == QStringLiteral("two"));
    CHECK(name_of(focus()) == "Two");
    CHECK(said(focus())->state().selected);

    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(name_of(focus()) == "All Songs");
    CHECK(said(focus())->role() == QAccessible::CheckBox);
    CHECK(said(focus())->state().checked);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(chosen() == 0);
    CHECK_FALSE(said(focus())->state().checked);
    QTest::keyClick(window, Qt::Key_Tab);
    CHECK(name_of(focus()) == "Song 0");
    CHECK(said(focus())->role() == QAccessible::CheckBox);
    CHECK_FALSE(said(focus())->state().checked);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(chosen() == 1);
    CHECK(said(focus())->state().checked);
    // One that cannot be ticked stays so.
    QTest::keyClick(window, Qt::Key_Down);
    CHECK(name_of(focus()) == "Song 1");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(chosen() == 1);
    CHECK_FALSE(said(focus())->state().checkable);

    CHECK(focused_after(window, Qt::Key_Tab) == "more");
    CHECK(said(focus())->role() == QAccessible::Button);
    CHECK(name_of(focus()) == "Advanced");
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(focus()->property("open").toBool());
    CHECK(focused_after(window, Qt::Key_Tab) == "head");
    CHECK(said(focus())->role() == QAccessible::ColumnHeader);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(focus()->property("clicks").toInt() == 1);

    auto* remove = accessible_named(item(window, "chip"), "Remove easter");
    CHECK(remove->role() == QAccessible::Button);
    const QSignalSpy removed(item(window, "chip"), SIGNAL(removeClicked()));
    remove->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    CHECK(removed.count() == 1);
    auto* tab = accessible_named(item(window, "strip"), "Bibles");
    CHECK(tab->role() == QAccessible::PageTab);
    CHECK(tab->state().selected);
}

TEST_CASE("Tab goes round each page of Settings, and all it reaches has a name", "[ui][keyboard][settings]")
{
    MemoryFacade facade;
    // Two rows, so the first can move down.
    for (const char* name : {"Doors", "Sermon"}) {
        auto timer = facade.timers()->newFields();
        timer.insert(QStringLiteral("name"), QString::fromLatin1(name));
        REQUIRE(facade.timers()->keepTimer(timer).isEmpty());
    }
    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    activate(window);

    for (const char* page : {"general", "library", "sync", "signage", "outputs", "stacks", "timers",
                             "remote", "bibles", "fonts", "tools"}) {
        INFO("page " << page);
        QQuickItem* settings = ui.open_settings(page);
        QSet<QQuickItem*> reached;
        bool round = false;
        for (int i = 0; i < 150 && !round; ++i) {
            QTest::keyClick(window, Qt::Key_Tab);
            QQuickItem* at = need(window->activeFocusItem());
            INFO("at " << at->metaObject()->className() << " " << focused(window));
            REQUIRE(settings->isAncestorOf(at));
            round = reached.contains(at);
            reached.insert(at);
            CHECK_FALSE(name_of(at).empty());
            if (!at->inherits("QQuickTextInput") && !at->inherits("QQuickTextEdit")) {
                CHECK(ringed(at));
            }
        }
        CHECK(round);
        // Every switch of General that can be worked is among them; one that
        // cannot has a name too.
        if (std::string(page) == "general") {
            int worked = 0;
            for (QQuickItem* at : visible_qml_items_of(settings, "ToggleSwitch")) {
                INFO("switch " << at->objectName().toStdString());
                CHECK_FALSE(name_of(at).empty());
                if (at->isEnabled()) {
                    ++worked;
                    CHECK(reached.contains(at));
                }
            }
            CHECK(worked > 1);
        }
        for (QQuickItem* list : visible_qml_items_of(settings, "WellList")) {
            if (list->property("count").toInt() > 0) {
                CHECK(std::ranges::any_of(reached, [&](QQuickItem* at) { return list->isAncestorOf(at); }));
            }
        }
    }
}

TEST_CASE("The operator window's keys work the live output whatever was clicked last", "[ui][keyboard][shortcuts]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    const auto folder = seventhslide::test::ui::image_folder(facade, "Pack", {"a.png", "b.png", "c.png", "d.png"});
    REQUIRE(facade.library_show().live()->playImageFolder(folder));
    auto* program = facade.library_show().program();
    REQUIRE(program->totalLines() == 4);

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    activate(window);
    laid_out(window);

    // No key but the live ones does anything (Space has no media to play), and
    // none moves the keyboard.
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
    QQuickItem* freeze = need(visible_named(window->contentItem(), QStringLiteral("transport_freeze")));
    REQUIRE(freeze->isEnabled());
    const QSignalSpy presses(freeze, SIGNAL(clicked()));
    click(window, centre_of(freeze));
    REQUIRE(presses.count() == 1);
    live_keys_only();
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(presses.count() == 1);

    // A library tab, and the library's search left with Escape.
    click(window, centre_of(need(visible_text_under(window->contentItem(), QStringLiteral("Bibles")))));
    laid_out(window);
    live_keys_only();
    auto* search = need(window->findChild<QQuickItem*>(QStringLiteral("librarySearch")));
    click(window, centre_of(search));
    REQUIRE(search->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Escape);
    live_keys_only();

    // A menu open over the window answers only Escape; while it is open the
    // live keys step nothing, as a menu has always had them.
    auto* menu = need(window->findChild<QObject*>(QStringLiteral("layoutMenu")));
    call(menu, "openAt");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
    const int line = program->lineCursor();
    for (const auto key : {Qt::Key_Home, Qt::Key_End, Qt::Key_Return, Qt::Key_Space, Qt::Key_Down, Qt::Key_Up}) {
        QTest::keyClick(window, key);
        CHECK_FALSE(is_qml_type(window->activeFocusItem(), "MenuItemRow"));
    }
    CHECK(program->lineCursor() == line);
    CHECK(menu->property("opened").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 5000));

    // Even one a screen reader focuses answers none.
    freeze->forceActiveFocus();
    REQUIRE(freeze->hasActiveFocus());
    CHECK_FALSE(ringed(freeze));
    live_keys_only();
    QTest::keyClick(window, Qt::Key_Return);
    CHECK(presses.count() == 1);

    // Settings takes Tab for its own while it is open, and gives the keys back.
    QQuickItem* settings = ui.open_settings("general");
    QTest::keyClick(window, Qt::Key_Tab);
    REQUIRE(settings->isAncestorOf(window->activeFocusItem()));
    call(settings, "close");
    laid_out(window);
    live_keys_only();
    CHECK(presses.count() == 1);
}

TEST_CASE("Space plays and pauses the Controller's video or audio", "[ui][keyboard][shortcuts]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    auto& rundown = *facade.library_show().rundown();
    REQUIRE(seventhslide::test::rundown_adds::add_video(rundown, QStringLiteral("clip.mp4")));
    REQUIRE(seventhslide::test::rundown_adds::add_audio(rundown, QStringLiteral("hymn.mp3")));
    auto* program = facade.library_show().program();

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    activate(window);
    laid_out(window);

    for (const int row : {0, 1}) {
        INFO("row " << row);
        REQUIRE(facade.library_show().live()->selectServiceItem(row));
        REQUIRE(program->mediaTransport());
        REQUIRE(program->mediaPlaying());
        QTest::keyClick(window, Qt::Key_Space);
        CHECK_FALSE(program->mediaPlaying());
        QTest::keyClick(window, Qt::Key_Space);
        CHECK(program->mediaPlaying());
    }

    // Held down, it toggles once.
    QTest::keyPress(window, Qt::Key_Space);
    for (int i = 0; i < 3; ++i) {
        QTest::simulateEvent(window, true, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "), true);
        CHECK_FALSE(program->mediaPlaying());
    }
    QTest::keyRelease(window, Qt::Key_Space);
    QTest::keyClick(window, Qt::Key_Space);
    REQUIRE(program->mediaPlaying());

    // It takes the list keys, so Return does not send the row picked.
    auto* service = need(qobject_cast<QQuickItem*>(ui.find_component("ServicePanel")));
    auto* rows = list_view_of(service, rundown.items());
    click(window, centre_of(row_of(rows, 1)));
    REQUIRE(service->property("hasListKeys").toBool());
    QTest::keyClick(window, Qt::Key_Space);
    REQUIRE_FALSE(program->mediaPlaying());
    QTest::keyClick(window, Qt::Key_Return);
    CHECK_FALSE(program->mediaPlaying());
    QTest::keyClick(window, Qt::Key_Space);
    REQUIRE(program->mediaPlaying());

    // In a field it is typed.
    auto* search = item(window, "librarySearch");
    click(window, centre_of(search));
    REQUIRE(search->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(search->property("text").toString() == QStringLiteral(" "));
    CHECK(program->mediaPlaying());
    QTest::keyClick(window, Qt::Key_Escape);

    // An open menu or window has the keys.
    auto* menu = need(window->findChild<QObject*>(QStringLiteral("layoutMenu")));
    call(menu, "openAt");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(program->mediaPlaying());
    QTest::keyClick(window, Qt::Key_Escape);
    REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 5000));
    QObject* settings = ui.find_component("AppSettingsDialog");
    call(settings, "openDialog");
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(program->mediaPlaying());
    call(settings, "close");
    laid_out(window);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK_FALSE(program->mediaPlaying());
}

TEST_CASE("Space plays and pauses the side the keys drive, and no other", "[ui][keyboard][shortcuts][preview]")
{
    MemoryFacade facade;
    auto& library_show = facade.library_show();
    REQUIRE(library_show.live()->playVideo(QStringLiteral("live.mp4")));
    REQUIRE(library_show.stacks()->setStackPreview(library_show.stacks()->focusedStackId(), true).isEmpty());
    REQUIRE(library_show.live()->playVideo(QStringLiteral("cued.mp4")));
    auto* program = library_show.program();
    auto* preview = library_show.preview();
    REQUIRE(program->mediaPlaying());
    REQUIRE(preview->mediaTransport());
    REQUIRE_FALSE(preview->mediaPlaying());

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    activate(window);
    laid_out(window);
    const auto work = [&](QQuickItem* well) {
        auto* face = need(well->findChild<QQuickItem*>(QStringLiteral("wellFace")));
        click(window, point_in(face, QPointF(3, 3)));
    };

    QTest::keyClick(window, Qt::Key_Space);
    CHECK_FALSE(program->mediaPlaying());
    CHECK_FALSE(preview->mediaPlaying());
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(program->mediaPlaying());

    work(item(window, "previewWell"));
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(preview->mediaPlaying());
    CHECK(program->mediaPlaying());

    // A side without media leaves the other's alone.
    const seventhslide::model::Song song{.lyrics = "[V1]\nOne", .verse_order = "v1"};
    library_show.live()->play_song(song);
    REQUIRE_FALSE(preview->mediaTransport());
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(program->mediaPlaying());

    work(program_well(window));
    QTest::keyClick(window, Qt::Key_Space);
    CHECK_FALSE(program->mediaPlaying());
}

TEST_CASE("Alt with a letter, Left or Right goes to a section of the side the keys drive",
          "[ui][keyboard][shortcuts][preview]")
{
    MemoryFacade facade;
    auto& library_show = facade.library_show();
    const seventhslide::model::Song song{
        .lyrics = "---[Verse:1]---\nA\nB\n\n---[Chorus:1]---\nC\nD\n\n---[Verse:2]---\nE\nF\n\n"
                  "---[Bridge:1]---\nG\n\n---[Other:2]---\nH",
        .verse_order = "v1 c1 v2 c1 b1 o2"};
    library_show.live()->play_song(song);
    auto* program = library_show.program();
    auto* preview = library_show.preview();

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    activate(window);
    laid_out(window);
    const auto alt = [&](Qt::Key key) {
        QTest::keyClick(window, key, Qt::AltModifier);
        return program->lineCursor();
    };

    CHECK(alt(Qt::Key_C) == 2);
    CHECK(alt(Qt::Key_S) == 4);
    CHECK(alt(Qt::Key_C) == 6);
    CHECK(alt(Qt::Key_A) == 0);
    CHECK(alt(Qt::Key_Right) == 2);
    CHECK(alt(Qt::Key_Left) == 0);
    CHECK(alt(Qt::Key_Left) == 0);
    // Not in the song.
    CHECK(alt(Qt::Key_X) == 0);

    // The keys these letters have without Alt are as they were.
    CHECK(alt(Qt::Key_B) == 8);
    CHECK_FALSE(library_show.live()->global_blank());
    CHECK(alt(Qt::Key_T) == 9);
    CHECK(alt(Qt::Key_F) == 9);
    CHECK_FALSE(library_show.live()->global_freeze());
    QTest::keyClick(window, Qt::Key_B);
    CHECK(library_show.live()->global_blank());
    CHECK(program->lineCursor() == 9);
    QTest::keyClick(window, Qt::Key_B);

    // Each is shown on the first line of what it goes to, whole.
    const auto hinted = [&](QQuickItem* well) {
        const auto key = QKeySequence(QStringLiteral("Alt+S")).toString(QKeySequence::NativeText);
        return visible_text_under(well, key) != nullptr;
    };
    CHECK(hinted(program_well(window)));

    // In a field, and under a dialog, they are not the show's.
    auto* search = item(window, "librarySearch");
    click(window, centre_of(search));
    REQUIRE(search->hasActiveFocus());
    CHECK(alt(Qt::Key_A) == 9);
    QTest::keyClick(window, Qt::Key_Escape);
    QQuickItem* settings = ui.open_settings("general");
    CHECK(alt(Qt::Key_A) == 9);
    call(settings, "close");
    laid_out(window);
    CHECK(alt(Qt::Key_A) == 0);

    // With a Preview, the side worked.
    REQUIRE(library_show.stacks()->setStackPreview(library_show.stacks()->focusedStackId(), true).isEmpty());
    library_show.live()->play_song(song);
    laid_out(window);
    CHECK(alt(Qt::Key_C) == 2);
    CHECK(preview->lineCursor() == 0);
    auto* preview_well = item(window, "previewWell");
    CHECK_FALSE(hinted(preview_well));
    click(window, point_in(need(preview_well->findChild<QQuickItem*>(QStringLiteral("wellFace"))),
                           QPointF(3, 3)));
    CHECK(alt(Qt::Key_S) == 2);
    CHECK(preview->lineCursor() == 4);
    CHECK(hinted(preview_well));
    CHECK_FALSE(hinted(program_well(window)));
}
