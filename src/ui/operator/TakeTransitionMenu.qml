pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Transition's menu (its ▾): take by a Cut or a Fade in place
// of the theme's transition, and how long the Fade takes, which is kept on
// this computer as it is changed. A take closes the menu; a length leaves it
// open for the Fade.
AppMenu {
    id: menu
    /// Untyped, as ControllerTakeColumn's is (Qt refuses the cycle);
    /// tools/panel_refs.py checks the names used on it.
    required property var column // ControllerColumn
    readonly property int fadeMs: menu.column.show
                                  ? menu.column.show.stacks.takeFadeMs : 500
    minWidth: 220

    /// Take by ``type`` ("cut" or "fade").
    function takeBy(type) {
        menu.close()
        menu.column.takeWith({ type: type, durationMs: type === "cut" ? 0 : menu.fadeMs })
    }

    MenuItemRow {
        objectName: "takeCut"
        label: TransitionKinds.label("cut")
        enabled: menu.column.canTake
        onTriggered: menu.takeBy("cut")
    }
    MenuItemRow {
        objectName: "takeFade"
        label: TransitionKinds.label("fade")
        enabled: menu.column.canTake
        onTriggered: menu.takeBy("fade")
    }

    MenuRule {}

    // The Fade's length: typed, or a step at a time with + and -.
    Item {
        width: parent.width
        implicitWidth: fadeLabel.implicitWidth + fadeField.width + 12 + 2 * Style.menuInset
        height: Style.menuControlRowH
        Text {
            id: fadeLabel
            anchors.left: parent.left
            anchors.leftMargin: Style.menuInset
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Fade length")
            color: Style.menuInk
            font.pixelSize: Style.fontBody
        }
        DurationField {
            id: fadeField
            objectName: "takeFadeLength"
            // Named by the row's own words.
            label: ""
            anchors.right: parent.right
            anchors.rightMargin: Style.menuInset
            anchors.verticalCenter: parent.verticalCenter
            compact: true
            fieldWidth: 76
            step: 100
            minValue: 100
            value: menu.fadeMs
            onCommit: function (n) {
                if (menu.column.show)
                    menu.column.show.stacks.setTakeFadeMs(n)
            }
        }
    }
}
