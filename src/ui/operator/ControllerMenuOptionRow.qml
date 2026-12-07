pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A row of the controller options menu: a title and hint, and a switch. A
// click anywhere on it flips the switch; ``toggled`` asks for the new state.
Item {
    id: optRow
    property string label: ""
    property string hint: ""
    property bool checked: false
    signal toggled(bool on)

    // The menu's width; as wide as the label and the switch ask, so the menu
    // grows to fit its longest label (AppMenu). Inset as MenuHeading is.
    width: parent ? parent.width : implicitWidth
    implicitWidth: 10 + labelText.implicitWidth + 8 + toggle.width + 10
    height: hint.length ? 48 : 32

    Column {
        anchors.left: parent.left
        anchors.leftMargin: 10
        anchors.right: toggle.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 1

        Text {
            id: labelText
            width: parent.width
            text: optRow.label
            color: Style.menuInk
            font.pixelSize: Style.fontBody
            elide: Text.ElideRight
        }
        Text {
            visible: optRow.hint.length > 0
            width: parent.width
            text: optRow.hint
            color: Style.textFaint
            font.pixelSize: Style.fontCaption
            wrapMode: Text.WordWrap
        }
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
        checked: optRow.checked
        onToggled: optRow.toggled(!optRow.checked)
    }
}
