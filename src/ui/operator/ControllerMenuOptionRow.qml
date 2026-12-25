pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A row of the controller options menu: a label and a switch. A click
// anywhere on it flips the switch; ``toggled`` asks for the new state.
Rectangle {
    id: optRow
    property string label: ""
    property bool checked: false
    signal toggled(bool on)

    // The menu's width; as wide as the label and the switch ask, so the menu
    // grows to fit its longest label (AppMenu). Inset as MenuHeading is.
    width: parent ? parent.width : implicitWidth
    implicitWidth: labelText.implicitWidth + 8 + toggle.width + 2 * Style.menuInset
    height: Style.menuControlRowH
    radius: Style.radiusSmall
    color: over.hovered ? Style.menuHover : "transparent"

    // The switch too, whose own pointer area lies over the row's.
    HoverHandler {
        id: over
    }

    Text {
        id: labelText
        anchors.left: parent.left
        anchors.leftMargin: Style.menuInset
        anchors.right: toggle.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: optRow.label
        color: over.hovered ? Style.textStrong : Style.menuInk
        font.pixelSize: Style.fontBody
        elide: Text.ElideRight
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: optRow.toggled(!optRow.checked)
    }

    ToggleSwitch {
        id: toggle
        anchors.right: parent.right
        anchors.rightMargin: Style.menuInset
        anchors.verticalCenter: parent.verticalCenter
        accessibleName: optRow.label
        checked: optRow.checked
        onToggled: optRow.toggled(!optRow.checked)
    }
}
