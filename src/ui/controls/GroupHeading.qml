import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The heading over a GroupList, with optional tools on the right.
Item {
    id: heading
    property string text: ""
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
            text: heading.text
            color: Style.textSoft
            font.pixelSize: Style.fontBody
            font.bold: true
        }
        Item { Layout.fillWidth: true }
        Row {
            id: toolRow
            spacing: 6
        }
    }
}
