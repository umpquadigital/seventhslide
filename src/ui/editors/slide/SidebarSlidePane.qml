import QtQuick
import SeventhSlide

// A tab's well: the slide's number at its head, ``tools`` at the head's
// right, and the tab's own content under it.
Rectangle {
    id: pane
    /// The slide the head names, from 0; none when -1.
    property int slideIndex: -1
    property alias tools: paneTools.data
    default property alias content: paneBody.data
    radius: Style.radiusLarge
    color: Style.wellBg
    border.color: Style.wellEdge
    clip: true

    Rectangle {
        id: paneHead
        x: 1
        y: 1
        width: parent.width - 2
        height: 26
        color: Style.wellHead
        Text {
            x: 10
            anchors.verticalCenter: parent.verticalCenter
            text: pane.slideIndex >= 0 ? qsTr("Slide %1").arg(pane.slideIndex + 1) : ""
            color: Style.textSoft
            font.pixelSize: Style.fontBody
            font.bold: true
        }
        Row {
            id: paneTools
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    Item {
        id: paneBody
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: paneHead.bottom
        anchors.bottom: parent.bottom
        anchors.margins: 1
    }
}
