import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The heading over a GroupList ("Organization", "Library tabs"), with room
// above to set it off from the group before, and an optional quiet note or
// tools on the right.
Item {
    id: heading
    property string text: ""
    /// A quieter word after the heading ("Front", "Back").
    property string note: ""
    property alias tools: toolRow.data
    /// Space above; the first heading under a page header uses less.
    property real topGap: 18
    /// Space between the heading and its group.
    readonly property int bottomGap: 7

    width: parent ? parent.width : implicitWidth
    implicitHeight: heading.topGap + Math.max(label.implicitHeight, toolRow.implicitHeight) + heading.bottomGap

    RowLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.bottomMargin: heading.bottomGap
        spacing: 8

        Text {
            id: label
            visible: heading.text.length > 0
            text: heading.text
            color: Style.textSoft
            font.pixelSize: Style.fontBody
            font.bold: true
        }
        Text {
            visible: heading.note.length > 0
            text: heading.note
            color: Style.textHint
            font.pixelSize: Style.fontSmall
        }
        Item { Layout.fillWidth: true }
        Row {
            id: toolRow
            spacing: 6
        }
    }
}
