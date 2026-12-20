pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A row of the controller options menu: a label and a switch. A click
// anywhere on it flips the switch; ``toggled`` asks for the new state.
Item {
    id: optRow
    property string label: ""
    property bool checked: false
    signal toggled(bool on)

    // The menu's width; as wide as the label and the switch ask, so the menu
    // grows to fit its longest label (AppMenu). Inset as MenuHeading is.
    width: parent ? parent.width : implicitWidth
    implicitWidth: 10 + labelText.implicitWidth + 8 + toggle.width + 10
    height: 32

    Text {
        id: labelText
        anchors.left: parent.left
        anchors.leftMargin: 10
        anchors.right: toggle.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: optRow.label
        color: Style.menuInk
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
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        accessibleName: optRow.label
        checked: optRow.checked
        onToggled: optRow.toggled(!optRow.checked)
    }
}
