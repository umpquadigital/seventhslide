import QtQuick
import SeventhSlide

// A tab's well: the slide's number at its head, and the tab's own content
// under it.
Rectangle {
    id: pane
    /// The slide the head names, from 0; none when -1.
    property int slideIndex: -1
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
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Style.groupRule
        }
        Text {
            x: 10
            anchors.verticalCenter: parent.verticalCenter
            text: pane.slideIndex >= 0 ? qsTr("Slide %1").arg(pane.slideIndex + 1) : ""
            color: Style.textSoft
            font.pixelSize: Style.fontBody
            font.bold: true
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
