// The shared controls (src/ui/controls): each loads, lays out the way pages
// rely on, and answers clicks the way its callers expect.

#include "test_qml.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QCursor>
#include <QPoint>
#include <QPointF>
#include <QPointingDevice>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariant>

namespace {

using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::item;
using seventhslide::test::need;
using seventhslide::test::point_in;
using seventhslide::test::QmlScene;
using seventhslide::test::row_of;
using seventhslide::test::type_text;
using seventhslide::test::visible_text_under;
using seventhslide::test::visible_items_of;

QQuickWindow* show(QmlScene& scene, const char* qml)
{
    auto* window = qobject_cast<QQuickWindow*>(scene.create(
        qml, QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/"))));
    REQUIRE(window != nullptr);
    window->show();
    REQUIRE(QTest::qWaitForWindowExposed(window));
    return window;
}

/// The one cell on screen of a glyph picker's grid that shows ``name``.
QQuickItem* glyph_cell(QQuickWindow* window, const char* name)
{
    QList<QQuickItem*> cells;
    for (QQuickItem* cell : visible_items_of(window->contentItem(), "QQuickRectangle")) {
        if (cell->property("modelData").toString() == QLatin1String(name)) {
            cells.push_back(cell);
        }
    }
    REQUIRE(cells.size() == 1);
    return cells.front();
}

// A page of shared controls, as the app declares them.
constexpr const char* k_all_qml = R"QML(
import QtQuick
import QtQuick.Layouts
import SeventhSlide as Ui

Window {
    width: 600; height: 700
    Column {
        width: 500
        spacing: 6
        Ui.PageHeader {
            width: parent.width
            title: "Stacks"
            text: "Stacks let you show more than one thing on screen at once."
            tools: Ui.AppButton { primary: true; size: "control"; label: "New" }
        }
        Ui.GroupList {
            width: parent.width
            Ui.GroupRow {
                Ui.HandleTile { draggable: true }
                Text { Layout.fillWidth: true; text: "Song / Item" }
                Ui.StatusBadge { text: "Highest" }
            }
            Ui.GroupRow { Text { text: "Lower Thirds" } }
            Ui.FormRow {
                objectName: "nameRow"
                width: parent.width
                label: "Name"
                Ui.DialogField { objectName: "nameField"; implicitWidth: Ui.Style.fieldLongW; text: "Lower Thirds" }
            }
        }
        Ui.ListWell {
            width: parent.width; height: 120
            Ui.WellPane {
                Layout.fillWidth: true; Layout.fillHeight: true
                title: "Libraries"
                Ui.PickRow { Layout.fillWidth: true; title: "Grace Church"; subtitle: "~/SeventhSlide"; selected: true; checked: true; trailingArrow: true }
                Ui.PickRow { Layout.fillWidth: true; title: "Archive"; trail: true }
            }
            Ui.WellPane {
                Layout.fillWidth: true; Layout.fillHeight: true
                ruleLeft: true
                title: "Profiles"
            }
        }
        Row {
            spacing: 6
            Ui.TagChip { text: "Sabbath" }
            Ui.StatusBadge { text: "In use"; tone: "blue" }
            Ui.SearchField { width: 180 }
            Ui.SegmentedControl { options: ["Guided", "XML"] }
            Ui.AppButton { objectName: "boldOn"; size: "control"; label: "B"; toggled: true }
        }
    }
}
)QML";

}  // namespace

TEST_CASE("The shared controls load together, a field as high as a button and at its row's right edge",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, k_all_qml);
    CHECK(visible_text_under(window->contentItem(), QStringLiteral("Grace Church")) != nullptr);

    QQuickItem* row = item(window, "nameRow");
    QQuickItem* field = item(window, "nameField");
    CHECK(field->height() == 26);
    CHECK(item(window, "boldOn")->height() == 26);
    const QPointF right = field->mapToItem(row, QPointF(field->width(), 0));
    CHECK(right.x() == row->width());
}

TEST_CASE("What is switched on is the primary blue, a button that destroys red, a footer's plain button flat",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    width: 600; height: 300
    /// How a button is painted: its fill, its outline and its label's ink.
    function look(button) {
        const stops = button.gradient.stops
        return [stops[0].color, stops[1].color, button.border.color, button.ink].join(" ")
    }
    readonly property string dangerWanted: [Ui.Style.btnDangerTop, Ui.Style.btnDangerBot,
                                            Ui.Style.btnDangerEdge, Ui.Style.textOnAccent].join(" ")
    readonly property string cancelWanted: [Ui.Style.btnFlat, Ui.Style.btnFlat,
                                            Ui.Style.btnFlat, Ui.Style.text].join(" ")
    readonly property color accent: Ui.Style.accent
    Column {
        spacing: 6
        Ui.AppButton { objectName: "primary"; label: "Save"; primary: true }
        Ui.RibbonButton { objectName: "ribbon"; label: "Line control"; toggled: true }
        Ui.AppButton { objectName: "danger"; label: "Delete"; danger: true }
        Ui.AppButton { objectName: "cancel"; label: "Cancel"; size: "standard" }
        Ui.RibbonStrip { objectName: "strip"; items: [{ id: "b", label: "B", on: true }, { id: "i", label: "I" }] }
        Ui.SearchFilterField { objectName: "filter"; width: 300; filtering: true; filterLabel: "Easter" }
    }
}
)QML");
    // On none of them: a button under the pointer is painted lighter.
    QTest::mouseMove(window, QPoint(590, 290));
    const auto look = [&](const char* name) {
        return call(window, "look", QVariant::fromValue(item(window, name))).toString().toStdString();
    };
    CHECK(look("ribbon") == look("primary"));
    CHECK(look("danger") == window->property("dangerWanted").toString().toStdString());
    CHECK(look("cancel") == window->property("cancelWanted").toString().toStdString());

    const QVariant blue = window->property("accent");
    const auto filled_blue = [&](const char* name) {
        int count = 0;
        for (QQuickItem* part : visible_items_of(item(window, name), "QQuickRectangle")) {
            count += part->property("color") == blue ? 1 : 0;
        }
        return count;
    };
    CHECK(filled_blue("strip") == 1);
    CHECK(filled_blue("filter") == 1);

    // Its label keeps its weight, so what is after it on the ribbon stays put.
    QQuickItem* ribbon = item(window, "ribbon");
    const qreal width = ribbon->width();
    REQUIRE(ribbon->setProperty("toggled", false));
    CHECK(ribbon->width() == width);
}

TEST_CASE("The shared controls show a name as it is written", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    width: 600; height: 900
    Column {
        width: 500
        Ui.BadgeText { text: "<b>badge" }
        Ui.DropdownField { width: 200; text: "<b>picked" }
        Ui.EmptyListNote { width: 500; hint: "<b>hint" }
        Ui.FormRow { width: 500; label: "<b>row"; hint: "<b>row hint" }
        Ui.IconToggleRow { width: 500; icon: "check"; label: "<b>toggle" }
        Ui.MenuItemRow { width: 200; label: "<b>entry"; shortcut: "<b>beside" }
        Ui.NoteText { width: 500; text: "<b>note" }
        Ui.PageHeader { width: 500; title: "<b>page" }
        Ui.PickTile { width: 200; name: "<b>tile" }
        Ui.SearchFilterField { width: 300; filtering: true; filterLabel: "<b>filter" }
        Ui.SectionTitle { width: 300; title: "<b>section" }
        Ui.StackMenuRow { width: 200; label: "<b>stack" }
        Ui.TableNameCell { width: 200; height: 30; text: "<b>cell" }
        Ui.TagChip { text: "<b>tag" }
        Ui.WellPane { width: 200; height: 60; title: "<b>pane" }
    }
    Ui.WindowShell { width: 400; height: 200; errorText: "<b>error" }
    Ui.AppDialog { open: true; title: "<b>dialog" }
    Ui.DragGhost { width: 200; label: "<b>dragged" }
}
)QML");
    QStringList shown = seventhslide::test::marks_as_written(window->contentItem());
    shown.replaceInStrings(QStringLiteral("<b>"), QString());
    CHECK(shown.join(QLatin1Char(',')).toStdString()
          == "badge,picked,hint,row,row hint,toggle,entry,beside,note,page,tile,filter,section,"
             "stack,cell,tag,pane,error,dialog,dragged");
}

TEST_CASE("A checklist field sums up what is ticked", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 400; height: 300
    property alias field: field
    Ui.ChecklistField {
        id: field
        manyText: field.checkedCount + " item types"
        model: [{ id: "a", label: "Songs" }, { id: "b", label: "Scripture" },
                { id: "c", label: "Images" }, { id: "d", label: "Videos" }]
    }
}
)QML");
    QObject* field = need(window->property("field").value<QObject*>());
    const auto summary = [&] { return field->property("text").toString(); };
    CHECK(summary() == QStringLiteral("Nothing"));
    field->setProperty("checkedIds", QStringList{QStringLiteral("b")});
    CHECK(summary() == QStringLiteral("Scripture"));
    field->setProperty("checkedIds", QStringList{QStringLiteral("c"), QStringLiteral("d")});
    CHECK(summary() == QStringLiteral("Images, Videos"));
    field->setProperty("checkedIds", QStringList{QStringLiteral("a"), QStringLiteral("b"),
                                                 QStringLiteral("c"), QStringLiteral("d")});
    CHECK(summary() == QStringLiteral("4 item types"));
}

TEST_CASE("A checklist stays open while boxes are ticked", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 400; height: 300
    property alias field: field
    property var ticked: []
    Ui.ChecklistField {
        id: field
        x: 20; y: 20
        model: [{ id: "songs", label: "Songs" }, { id: "bible", label: "Scripture" }]
        checkedIds: win.ticked
        onToggled: function (id) {
            const t = win.ticked.slice()
            const i = t.indexOf(id)
            if (i >= 0) t.splice(i, 1); else t.push(id)
            win.ticked = t
        }
    }
}
)QML");
    QObject* field = need(window->property("field").value<QObject*>());
    click(window, centre_of(qobject_cast<QQuickItem*>(field)));
    REQUIRE(field->property("open").toBool());

    // Popups sit in the window's overlay, under its content item.
    QQuickItem* overlay = window->contentItem();
    QQuickItem* songs = need(visible_text_under(overlay, QStringLiteral("Songs")));
    click(window, centre_of(songs));
    CHECK(window->property("ticked").toStringList() == QStringList{QStringLiteral("songs")});
    CHECK(field->property("open").toBool());

    QQuickItem* bible = need(visible_text_under(overlay, QStringLiteral("Scripture")));
    click(window, centre_of(bible));
    CHECK(window->property("ticked").toStringList()
          == (QStringList{QStringLiteral("songs"), QStringLiteral("bible")}));
    CHECK(field->property("open").toBool());

    // A click elsewhere closes it.
    click(window, QPoint(390, 290));
    CHECK_FALSE(field->property("open").toBool());
}

TEST_CASE("An icon picker hands back the glyph chosen and closes", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 500; height: 400
    property alias picker: picker
    property string chosen: ""
    Ui.IconPickerButton {
        id: picker
        x: 400; y: 20
        icons: ["display", "person", "video"]
        current: "display"
        onPicked: function (id) { win.chosen = id }
    }
}
)QML");
    auto* picker = need(window->property("picker").value<QQuickItem*>());
    click(window, centre_of(picker));
    REQUIRE(picker->property("menuOpen").toBool());

    // The grid's second glyph is "person".
    QQuickItem* person = glyph_cell(window, "person");
    // The grid lines up with the button's right edge.
    const QPointF buttonRight = picker->mapToScene(QPointF(picker->width(), 0));
    CHECK(person->mapToScene(QPointF(0, 0)).x() < buttonRight.x());

    click(window, centre_of(person));
    CHECK(window->property("chosen").toString() == QStringLiteral("person"));
    CHECK_FALSE(picker->property("menuOpen").toBool());
}

TEST_CASE("A menu is as wide as its widest item", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 700; height: 300
    property alias menu: menu
    Ui.AppButton { id: opener; x: 20; y: 20; label: "Add" }
    Ui.AppMenu {
        id: menu
        anchorItem: opener
        Ui.MenuItemRow { icon: "display"; label: "Display" }
        Ui.MenuItemRow {
            objectName: "long"
            icon: "video"
            label: "Virtual Camera"
            detail: "Needs v4l2loopback. Load it, then reopen this window."
            enabled: false
        }
    }
}
)QML");
    QObject* menu = need(window->property("menu").value<QObject*>());
    call(menu, "openAt");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));

    auto* longest = need(window->findChild<QQuickItem*>(QStringLiteral("long")));
    CHECK(menu->property("width").toReal() > 196);
    // The item gets all the width it asks for, so its reason is not cut off.
    CHECK(longest->width() >= longest->implicitWidth());
}

TEST_CASE("A menu too tall for either side scrolls beside its field, not over it",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 700; height: 400
    property alias menu: menu
    property alias opener: opener
    Ui.AppButton { id: opener; x: 20; y: 260; label: "Font" }
    Ui.AppMenu {
        id: menu
        anchorItem: opener
        Repeater {
            model: 40
            Ui.MenuItemRow { required property int index; label: "Font " + index }
        }
    }
}
)QML");
    QObject* menu = need(window->property("menu").value<QObject*>());
    auto* opener = need(window->property("opener").value<QQuickItem*>());
    call(menu, "openAt");
    REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));
    QTest::qWait(0);
    // More room above the field than below: it opens there, and stops short
    // of the field.
    const double top = menu->property("y").toReal();
    const double bottom = top + menu->property("height").toReal();
    CHECK(top >= 4);
    CHECK(bottom <= opener->y());
    CHECK(bottom > opener->y() - 12);
}

TEST_CASE("A ribbon dropdown's menu is placed for its rows as it opens", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 700; height: 400
    Ui.RibbonDropdown {
        objectName: "low"
        x: 20; y: 340
        options: ["a", "b", "c", "d", "e", "f"].map(id => ({ value: id, label: "Option " + id }))
    }
}
)QML");
    QQuickItem* low = item(window, "low");
    QObject* menu = seventhslide::test::need_qml_object(low, "AppMenu");
    // Its rows are made as it opens: over its field at once, each time.
    for (int i = 0; i < 2; ++i) {
        call(menu, "openAt");
        const double bottom = menu->property("y").toReal() + menu->property("height").toReal();
        CHECK(menu->property("height").toReal() > 60);
        CHECK(bottom <= low->y());
        CHECK(bottom > low->y() - 12);
        REQUIRE(QMetaObject::invokeMethod(menu, "close"));
        QTest::qWait(0);
    }
}

TEST_CASE("A menu that fits neither side covers its anchor unless kept clear of it",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 700; height: 400
    property alias menu: menu
    property alias opener: opener
    Ui.AppButton { id: opener; x: 20; y: 170; label: "Filter" }
    Ui.AppMenu {
        id: menu
        anchorItem: opener
        Repeater {
            model: 9
            Ui.MenuItemRow { required property int index; label: "Tag " + index }
        }
    }
}
)QML");
    QObject* menu = need(window->property("menu").value<QObject*>());
    auto* opener = need(window->property("opener").value<QQuickItem*>());
    const auto open = [&] {
        call(menu, "openAt");
        REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));
        QTest::qWait(0);
    };
    const auto top = [&] { return menu->property("y").toReal(); };
    const auto bottom = [&] { return top() + menu->property("height").toReal(); };
    const double anchorTop = opener->y();
    const double anchorBottom = opener->y() + opener->height();

    // Taller than the room on either side, though it fits the window: all of
    // it in sight, over its anchor.
    open();
    CHECK(top() >= 4);
    CHECK(bottom() > anchorTop);
    CHECK(top() < anchorBottom);
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 2000));

    // Kept clear: on the roomier side (below), scrolling there.
    menu->setProperty("keepAnchorClear", true);
    open();
    CHECK(top() >= anchorBottom);
    CHECK(bottom() <= window->height() - 4);
}

TEST_CASE("A menu gives the keyboard back to what had it as it closes", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 500; height: 400
    property alias menu: menu
    property alias owner: owner
    property alias other: other
    property int escapes: 0
    // In a focus scope, as a dialog's page is: Qt's own handing back focuses
    // the item within its scope, and the keyboard stays with the window.
    FocusScope {
        width: 100; height: 30
        Item {
            id: owner
            anchors.fill: parent
            Keys.onEscapePressed: win.escapes++
        }
    }
    Ui.AppButton { id: opener; x: 20; y: 40; label: "Sort" }
    TextInput { id: other; y: 200; width: 100; height: 20 }
    Ui.AppMenu {
        id: menu
        anchorItem: opener
        Ui.MenuItemRow { label: "Name" }
    }
}
)QML");
    QObject* menu = need(window->property("menu").value<QObject*>());
    auto* owner = need(window->property("owner").value<QQuickItem*>());
    auto* other = need(window->property("other").value<QQuickItem*>());
    const auto open = [&] {
        call(menu, "openAt");
        REQUIRE(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));
    };
    const auto closed = [&] {
        REQUIRE(QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 2000));
    };

    // Escape closes the menu, and the next one reaches what had the keyboard.
    owner->forceActiveFocus();
    REQUIRE(owner->hasActiveFocus());
    open();
    CHECK_FALSE(owner->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Escape);
    closed();
    CHECK(owner->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK(window->property("escapes").toInt() == 1);

    // A click elsewhere closes it and lands: what was clicked has the keyboard.
    owner->forceActiveFocus();
    open();
    click(window, centre_of(other));
    closed();
    CHECK(other->hasActiveFocus());

    // Focus that moved on while it was open (a row put it in a field) stays.
    owner->forceActiveFocus();
    open();
    other->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    closed();
    CHECK(other->hasActiveFocus());
}

TEST_CASE("A window shell's rail asks for a page and its footer for Save", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 760; height: 600
    property alias shell: shell
    property string page: "general"
    property int saves: 0
    property int cancels: 0
    Ui.WindowShell {
        id: shell
        anchors.fill: parent
        title: "Settings"
        pages: [{ id: "general", label: "General", icon: "settings" },
                { id: "stacks", label: "Stacks", icon: "layers" }]
        page: win.page
        onPageActivated: function (id) { win.page = id }
        onAccepted: win.saves++
        onCanceled: win.cancels++
        Text { objectName: "pageText"; text: "Page " + win.page }
    }
}
)QML");
    QQuickItem* root = window->contentItem();
    QQuickItem* stacks = need(visible_text_under(root, QStringLiteral("Stacks")));
    click(window, centre_of(stacks));
    CHECK(window->property("page").toString() == QStringLiteral("stacks"));

    // The page sits inside the padding, right of the rail and under the bar.
    QQuickItem* text = item(window, "pageText");
    const QPointF at = text->mapToScene(QPointF(0, 0));
    CHECK(at.x() >= 184 + 28);
    CHECK(at.y() >= 44 + 18);

    click(window, centre_of(need(visible_text_under(root, QStringLiteral("Save")))));
    CHECK(window->property("saves").toInt() == 1);

    // A page whose changes apply at once shows Close alone, which cancels.
    window->property("shell").value<QObject*>()->setProperty("closeOnly", true);
    CHECK(visible_text_under(root, QStringLiteral("Save")) == nullptr);
    click(window, centre_of(need(visible_text_under(root, QStringLiteral("Close")))));
    CHECK(window->property("cancels").toInt() == 1);
}

TEST_CASE("An icon-only button shows its hint as a tip while the pointer rests on it until pressed, and is named by it",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    property alias button: button
    readonly property string buttonName: button.Accessible.name
    readonly property string labelledName: labelled.Accessible.name
    readonly property string labelledDescription: labelled.Accessible.description
    // Clipped, as a panel is: the tip is drawn over it all the same.
    Item {
        x: 20; y: 20; width: 40; height: 30
        clip: true
        Ui.AppButton { id: button; icon: "trash"; hint: "Delete slide" }
    }
    Ui.AppButton { id: labelled; x: 20; y: 120; label: "Save"; hint: "Save the song" }
}
)QML");
    CHECK(window->property("buttonName").toString() == QStringLiteral("Delete slide"));
    // A button with a label is named by it; its hint describes it.
    CHECK(window->property("labelledName").toString() == QStringLiteral("Save"));
    CHECK(window->property("labelledDescription").toString() == QStringLiteral("Save the song"));

    auto* button = need(window->property("button").value<QQuickItem*>());
    // The tip's words, drawn on the overlay: a Text, not the HintTip that
    // carries them.
    const auto tip = [window]() -> QQuickItem* {
        for (QQuickItem* item : visible_items_of(window->contentItem(), "QQuickText")) {
            if (item->property("text").toString() == QStringLiteral("Delete slide"))
                return item;
        }
        return nullptr;
    };
    CHECK(tip() == nullptr);
    QTest::mouseMove(window, centre_of(button));
    REQUIRE(seventhslide::test::wait_until([&] { return tip() != nullptr; }, 3000));
    // Under the button, whole: not cut by the item that clips the button.
    const QRectF at = tip()->mapRectToScene(QRectF(0, 0, tip()->width(), tip()->height()));
    CHECK(at.top() > button->mapToScene(QPointF(0, button->height())).y());
    // The tip takes no pointer: moving on the button keeps it hovered, and
    // the tip with it.
    QTest::mouseMove(window, centre_of(button) + QPoint(2, 0));
    CHECK(button->property("hovered").toBool());
    CHECK(tip() != nullptr);

    // A press puts it away, and it is not made again while the pointer stays.
    QObject* hint = seventhslide::test::need_qml_object(button, "HintTip");
    QTest::mousePress(window, Qt::LeftButton, {}, centre_of(button));
    CHECK_FALSE(hint->property("active").toBool());
    QTest::mouseRelease(window, Qt::LeftButton, {}, centre_of(button));
    QTest::mouseMove(window, centre_of(button) + QPoint(-2, 0));
    CHECK_FALSE(hint->property("active").toBool());
    CHECK(seventhslide::test::wait_until([&] { return tip() == nullptr; }, 3000));

    // Away, and back: it comes again.
    QTest::mouseMove(window, QPoint(250, 180));
    CHECK_FALSE(hint->property("active").toBool());
    QTest::mouseMove(window, centre_of(button));
    CHECK(hint->property("active").toBool());
    QTest::mouseMove(window, QPoint(250, 180));
    CHECK(seventhslide::test::wait_until([&] { return tip() == nullptr; }, 3000));
}

TEST_CASE("A search field shows the owner's value after typing, when the owner clears it",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 400; height: 200
    property string query: ""
    property alias filterField: filterField
    property alias plainField: plainField
    Ui.SearchFilterField {
        id: filterField
        y: 10
        text: win.query
        onEdited: function (v) { win.query = v }
    }
    Ui.SearchField {
        id: plainField
        y: 60
        width: 200
        text: win.query
        onEdited: function (v) { win.query = v }
    }
}
)QML");
    auto* filterField = need(window->property("filterField").value<QQuickItem*>());
    click(window, centre_of(filterField) - QPoint(60, 0));
    type_text(window, QStringLiteral("grace"));
    CHECK(window->property("query").toString() == QStringLiteral("grace"));

    // The owner clears its search (a reset): both fields show it.
    window->setProperty("query", QString());
    QTest::qWait(10);
    const auto shown = [](QQuickItem* field) {
        return seventhslide::test::text_input_in(field)->property("text").toString();
    };
    auto* plainField = need(window->property("plainField").value<QQuickItem*>());
    CHECK(shown(filterField).isEmpty());
    CHECK(shown(plainField).isEmpty());

    // Escape leaves the one with a button.
    CHECK(filterField->property("inputFocused").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK_FALSE(filterField->property("inputFocused").toBool());

    // The plain one, with the caret still in it; Escape leaves it.
    call(plainField, "focusInput");
    type_text(window, QStringLiteral("hymn"));
    CHECK(window->property("query").toString() == QStringLiteral("hymn"));
    window->setProperty("query", QString());
    CHECK(shown(plainField).isEmpty());
    CHECK(plainField->property("inputFocused").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK_FALSE(plainField->property("inputFocused").toBool());
}

// A search fused with a filter button: the I-beam over the search part, the
// pointing hand over the button, and a press on the magnifier puts the caret
// in the field rather than reaching what is under it.
TEST_CASE("A search with a filter button shows the I-beam and takes a press on its magnifier",
          "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 400; height: 200
    property int underneath: 0
    property int filterClicks: 0
    property alias field: field
    MouseArea {
        anchors.fill: parent
        onPressed: win.underneath += 1
    }
    Ui.SearchFilterField {
        id: field
        x: 10; y: 10
        onFilterClicked: win.filterClicks += 1
    }
}
)QML");
    auto* field = need(window->property("field").value<QQuickItem*>());
    auto* button = need(field->property("filterButton").value<QQuickItem*>());
    const QPoint origin = field->mapToScene(QPointF(0, 0)).toPoint();
    const QPoint magnifier = origin + QPoint(14, int(field->height() / 2));
    const QPoint words = origin + QPoint(60, int(field->height() / 2));
    const QPoint above_words = origin + QPoint(60, 2);
    const auto cursor_at = [&](QPoint p) {
        QTest::mouseMove(window, p);
        QTest::qWait(10);
        return window->cursor().shape();
    };
    CHECK(cursor_at(magnifier) == Qt::IBeamCursor);
    CHECK(cursor_at(words) == Qt::IBeamCursor);
    CHECK(cursor_at(above_words) == Qt::IBeamCursor);
    CHECK(cursor_at(centre_of(button)) == Qt::PointingHandCursor);

    click(window, magnifier);
    CHECK(field->property("inputFocused").toBool());
    CHECK(window->property("underneath").toInt() == 0);

    click(window, centre_of(button));
    CHECK(window->property("filterClicks").toInt() == 1);
}

TEST_CASE("A marquee is drawn where it was dragged, in a scrolled list too", "[ui][unified][selection]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    width: 300; height: 200
    property alias rows: rows
    property alias chosen: chosen
    ListView {
        id: rows
        anchors.fill: parent
        model: 50
        delegate: Item { width: 300; height: 20 }
        Ui.MarqueeRect {
            objectName: "marquee"
            selection: chosen
        }
    }
    Ui.ListSelection {
        id: chosen
        keyRole: 0
        view: rows
    }
}
)QML");
    auto* list = need(window->property("rows").value<QQuickItem*>());
    QObject* selection = need(window->property("chosen").value<QObject*>());
    QQuickItem* marquee = item(window, "marquee");

    // The rows are laid out before the list is scrolled, so the scroll
    // stays where it is put.
    const auto scroll_to = [list](double y) {
        REQUIRE(QMetaObject::invokeMethod(list, "forceLayout"));
        REQUIRE(list->setProperty("contentY", y));
        REQUIRE(QMetaObject::invokeMethod(list, "forceLayout"));
        REQUIRE(list->property("contentY").toDouble() == y);
    };
    const auto at = [list, marquee] { return marquee->mapToItem(list, QPointF(0, 0)); };
    CHECK(marquee->parentItem() == list);

    // Its corners are in the list's content: 200 px down, the list scrolled
    // by 200 px, it is at the list's top.
    scroll_to(200.0);
    REQUIRE(selection->setProperty("marqueeX1", 10.0));
    REQUIRE(selection->setProperty("marqueeY1", 210.0));
    REQUIRE(selection->setProperty("marqueeX2", 110.0));
    REQUIRE(selection->setProperty("marqueeY2", 250.0));
    REQUIRE(selection->setProperty("marqueeActive", true));
    CHECK(marquee->isVisible());
    const QPointF top = at();
    INFO("the marquee at " << top.x() << ", " << top.y() << " in the list");
    CHECK(top == QPointF(10, 10));
    CHECK(marquee->size() == QSizeF(100, 40));

    // Scrolled further, it moves with the rows under it.
    scroll_to(100.0);
    const QPointF lower = at();
    INFO("then at " << lower.x() << ", " << lower.y());
    CHECK(lower == QPointF(10, 110));

    REQUIRE(selection->setProperty("marqueeActive", false));
    CHECK_FALSE(marquee->isVisible());
}

TEST_CASE("A row pressed is clicked or, moved past a few pixels, dragged", "[ui][unified]")
{
    QmlScene scene;
    QQuickWindow* window = show(scene, R"QML(
import QtQuick
import SeventhSlide as Ui
Window {
    id: win
    width: 300; height: 200
    property bool drags: true
    /// What the rows said since it was last read, moves in a row as one.
    property string said: ""
    function say(what) {
        if (what !== "moved" || !said.endsWith("moved "))
            said += what + " "
    }
    ListView {
        objectName: "rows"
        x: 50; y: 50
        width: 200; height: 100
        model: 20
        delegate: Ui.PickRow {
            title: "Row"
            draggable: win.drags
            onClicked: win.say("clicked")
            onDoubleClicked: win.say("doubleClicked")
            onDragStarted: win.say("started")
            onDragMoved: win.say("moved")
            onDropped: win.say("dropped")
            onDragCanceled: win.say("canceled")
        }
    }
}
)QML");
    QQuickItem* rows = item(window, "rows");
    const auto said = [window] {
        const QString out = window->property("said").toString().trimmed();
        window->setProperty("said", QString());
        return out;
    };
    const auto press = [window](QPoint at) { QTest::mousePress(window, Qt::LeftButton, {}, at); };
    const auto move = [window](QPoint to) { QTest::mouseMove(window, to); };
    const auto release = [window](QPoint at) { QTest::mouseRelease(window, Qt::LeftButton, {}, at); };
    const QPoint at = centre_of(row_of(rows, 1));

    press(at);
    release(at);
    CHECK(said() == QStringLiteral("clicked"));
    QTest::mouseDClick(window, Qt::LeftButton, {}, at);
    CHECK(said() == QStringLiteral("clicked doubleClicked"));
    QTest::mouseClick(window, Qt::RightButton, {}, at);
    CHECK(said().isEmpty());

    // Six pixels are no drag yet, and no click once they leave the row.
    press(at);
    move(at + QPoint(6, 0));
    release(at + QPoint(6, 0));
    CHECK(said() == QStringLiteral("clicked"));
    const QPoint edge = point_in(row_of(rows, 0), QPointF(100, 3));
    press(edge);
    move(edge - QPoint(0, 6));
    release(edge - QPoint(0, 6));
    CHECK(said().isEmpty());

    // Seven are, on the row and off it, and a drag's release is no click.
    for (const QPoint to : {at + QPoint(20, 0), QPoint(290, 10)}) {
        press(at);
        move(at + QPoint(7, 0));
        move(to);
        release(to);
        CHECK(said() == QStringLiteral("started moved dropped"));
    }
    press(at);
    move(at + QPoint(7, 0));
    move(at + QPoint(20, 0));
    REQUIRE(window->mouseGrabberItem() != nullptr);
    window->mouseGrabberItem()->ungrabMouse();
    release(at);
    CHECK(said() == QStringLiteral("started moved canceled"));
    press(at);
    release(at);
    CHECK(said() == QStringLiteral("clicked"));

    // A finger drags the row; the list stays. Each move is waited for, as the
    // window hands on several that come between two frames as one.
    static QPointingDevice* const finger = QTest::createTouchDevice();
    const auto wait_for = [&](const char* what) {
        return QTest::qWaitFor([&] { return window->property("said").toString().contains(QLatin1String(what)); });
    };
    QTest::touchEvent(window, finger).press(0, at);
    QTest::touchEvent(window, finger).move(0, at - QPoint(0, 20));
    REQUIRE(wait_for("started"));
    REQUIRE(window->setProperty("said", QString()));
    QTest::touchEvent(window, finger).move(0, at - QPoint(0, 40));
    REQUIRE(wait_for("moved"));
    CHECK(rows->property("contentY").toReal() == 0);
    QTest::touchEvent(window, finger).release(0, at - QPoint(0, 40));
    CHECK(said() == QStringLiteral("moved dropped"));

    // A row that does not drag is clicked though it was moved sideways, and a
    // finger scrolls its list.
    REQUIRE(window->setProperty("drags", false));
    press(at);
    move(at + QPoint(20, 0));
    release(at + QPoint(20, 0));
    CHECK(said() == QStringLiteral("clicked"));
    const QPoint low = centre_of(row_of(rows, 2));
    QTest::touchEvent(window, finger).press(0, low);
    int up = 0;
    REQUIRE(QTest::qWaitFor([&] {
        up += 5;
        QTest::touchEvent(window, finger).move(0, low - QPoint(0, up));
        return rows->property("contentY").toReal() > 0;
    }));
    QTest::touchEvent(window, finger).release(0, low - QPoint(0, up));
    CHECK(said().isEmpty());
}
