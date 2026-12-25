import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A choice as a tile, clicked to open what sets it (a theme's, a screen's
// audio fades): a small framed picture, what is declared inside, then two
// lines, what the choice is and what it is set to. The caller gives it a
// width.
Rectangle {
    id: tile

    default property alias picture: frame.data
    property string label: ""
    property string name: ""
    property color nameInk: Style.textBright
    readonly property int thumbW: 68
    readonly property int thumbH: 38

    signal clicked()

    implicitHeight: tile.thumbH + 12
    radius: Style.radiusSmall
    color: Style.fieldFace
    border.color: hover.containsMouse ? Style.controlEdgeHover : Style.controlEdge

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 10
        spacing: 10

        Rectangle {
            id: frame
            Layout.preferredWidth: tile.thumbW
            Layout.preferredHeight: tile.thumbH
            radius: 2
            color: Style.thumbWellDark
            border.color: Style.controlEdge
            clip: true
        }
        Column {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 1
            Text {
                width: parent.width
                text: tile.label
                color: Style.textCaption
                font.pixelSize: Style.fontSmall
                elide: Text.ElideRight
            }
            Text {
                width: parent.width
                text: tile.name
                textFormat: Text.PlainText
                color: tile.nameInk
                font.pixelSize: Style.fontBody
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }
        Image {
            Layout.preferredWidth: 10
            Layout.preferredHeight: 10
            source: Icons.url("chevronDown", Style.chevronInk, 2.5)
            sourceSize: Qt.size(10, 10)
        }
    }

    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: tile.clicked()
    }
}
