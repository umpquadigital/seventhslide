import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A table cell of a name, and under it how many items it holds, as the
// Services and Signage Programs tables have them. The name is bold and white
// in a ``selected`` row; the count quiet, a step brighter in a ``live`` one
// (the row's blue). ``itemCount`` -1 says nothing under the name.
Item {
    id: cell
    property string text: ""
    property int itemCount: -1
    property bool selected: false
    property bool live: false

    Layout.fillWidth: true
    Layout.fillHeight: true

    Column {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Text {
            width: parent.width
            text: cell.text
            color: cell.selected && !cell.live ? Style.textStrong : Style.text
            font.pixelSize: Style.fontBody
            font.weight: cell.selected ? Font.DemiBold : Font.Normal
            elide: Text.ElideRight
        }
        Text {
            visible: cell.itemCount >= 0
            width: parent.width
            text: cell.itemCount === 0 ? qsTr("No items")
                : cell.itemCount === 1 ? qsTr("1 item")
                : qsTr("%1 items").arg(cell.itemCount)
            color: cell.live ? Style.textSoft : Style.textCaption
            font.pixelSize: Style.fontSmall
            elide: Text.ElideRight
        }
    }
}
