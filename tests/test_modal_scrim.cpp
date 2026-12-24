#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"
#include "ui_test_helpers.hpp"

#include <QCoreApplication>
#include <QPoint>
#include <QQuickWindow>
#include <QTest>

using seventhslide::test::click;
using seventhslide::test::wheel;

TEST_CASE("A modal scrim keeps hover, wheel and clicks off what is behind it", "[ui][modal]")
{
    seventhslide::test::QmlScene scene;
    auto* window = qobject_cast<QQuickWindow*>(scene.create(R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 200; height: 200; visible: true
    property int hovers: 0
    property int wheels: 0
    property int presses: 0
    property int scrimClicks: 0
    property alias scrimVisible: scrim.visible

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.AllButtons
        onPositionChanged: win.hovers++
        onWheel: function (wheel) { win.wheels++ }
        onPressed: win.presses++
    }
    Ui.ModalScrim {
        id: scrim
        anchors.fill: parent
        onClicked: win.scrimClicks++
    }
}
)QML"));
    REQUIRE(window != nullptr);
    QCoreApplication::processEvents();

    const QPoint centre(100, 100);
    QTest::mouseMove(window, centre);
    QTest::mouseMove(window, centre + QPoint(5, 5));
    wheel(window, centre, 120);
    click(window, centre, {}, Qt::RightButton);
    REQUIRE(window->property("hovers").toInt() == 0);
    REQUIRE(window->property("wheels").toInt() == 0);
    REQUIRE(window->property("presses").toInt() == 0);
    // A right click is swallowed, not treated as "close the dialog".
    REQUIRE(window->property("scrimClicks").toInt() == 0);

    click(window, centre);
    REQUIRE(window->property("scrimClicks").toInt() == 1);
    REQUIRE(window->property("presses").toInt() == 0);

    // Without the scrim the same events do reach the area: the harness is live.
    window->setProperty("scrimVisible", false);
    // Two places the pointer is not at: Qt drops a move to where it is.
    QTest::mouseMove(window, centre + QPoint(-5, -5));
    QTest::mouseMove(window, centre + QPoint(-10, -10));
    wheel(window, centre, 120);
    click(window, centre);
    REQUIRE(window->property("hovers").toInt() > 0);
    REQUIRE(window->property("wheels").toInt() == 1);
    REQUIRE(window->property("presses").toInt() == 1);
}

TEST_CASE("Stacked modal scrims dim the window once", "[ui][modal]")
{
    seventhslide::test::QmlScene scene;
    auto* window = qobject_cast<QQuickWindow*>(scene.create(R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    width: 200; height: 200; visible: true
    property alias pickerVisible: picker.visible
    property alias sheetVisible: sheet.visible
    property alias confirmVisible: confirm.visible
    readonly property bool open: Ui.Modals.open
    readonly property string dimmer: Ui.Modals.dimmer ? Ui.Modals.dimmer.objectName : ""

    // A colour picker's scrim takes input but has no tint.
    Ui.ModalScrim { id: picker; objectName: "picker"; anchors.fill: parent; visible: false }
    Ui.ModalScrim {
        id: sheet; objectName: "sheet"; anchors.fill: parent; visible: false
        tint: Ui.Style.sheetScrim
    }
    Ui.ModalScrim {
        id: confirm; objectName: "confirm"; anchors.fill: parent; visible: false
        tint: Ui.Style.modalScrim
    }
}
)QML"));
    REQUIRE(window != nullptr);
    QCoreApplication::processEvents();
    const auto dimmer = [&] { return window->property("dimmer").toString(); };

    REQUIRE_FALSE(window->property("open").toBool());
    REQUIRE(dimmer().isEmpty());

    // An untinted scrim is a modal, but dims nothing.
    window->setProperty("pickerVisible", true);
    REQUIRE(window->property("open").toBool());
    REQUIRE(dimmer().isEmpty());

    // The sheet dims; a confirm over it does not dim again.
    window->setProperty("sheetVisible", true);
    window->setProperty("confirmVisible", true);
    REQUIRE(dimmer() == QStringLiteral("sheet"));

    // The confirm takes over the dim only once the sheet has gone.
    window->setProperty("sheetVisible", false);
    REQUIRE(dimmer() == QStringLiteral("confirm"));

    // Shown again, the sheet is now over the confirm, which keeps the dim.
    window->setProperty("sheetVisible", true);
    REQUIRE(dimmer() == QStringLiteral("confirm"));

    window->setProperty("confirmVisible", false);
    window->setProperty("sheetVisible", false);
    window->setProperty("pickerVisible", false);
    REQUIRE_FALSE(window->property("open").toBool());
    REQUIRE(dimmer().isEmpty());
}
