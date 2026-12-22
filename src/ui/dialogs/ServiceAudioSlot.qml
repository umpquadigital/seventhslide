pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One output's audio fades in Service Settings' Themes page, beside its media
// theme: headed Audio, a tile like a theme's (ThemeSlot) saying Timing
// adjusted when the service sets any of them there, Output Default when it
// sets none. Clicking it opens ServiceAudioDialog on that output.
Column {
    id: audioSlot

    required property ServiceAudioState fades
    required property ServiceAudioDialog audioDialog
    required property string outputId
    required property string outputName
    /// Whether the service sets any of the output's fades.
    readonly property bool adjusted: audioSlot.fades.adjusted(audioSlot.outputId)

    spacing: 4

    Text {
        width: parent.width
        text: qsTr("Audio")
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
        elide: Text.ElideRight
    }

    Rectangle {
        id: tile
        objectName: "serviceAudioSlot"
        readonly property int thumbW: 68
        readonly property int thumbH: 38

        width: parent.width
        height: tile.thumbH + 12
        radius: Style.radiusSmall
        color: Style.fieldFace
        border.color: tileHover.containsMouse ? Style.controlEdgeHover : Style.controlEdge

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 10
            spacing: 10

            Rectangle {
                Layout.preferredWidth: tile.thumbW
                Layout.preferredHeight: tile.thumbH
                radius: 2
                color: Style.thumbWellDark
                border.color: Style.controlEdge

                Image {
                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    source: Icons.url("audio", audioSlot.adjusted ? Style.textSoft : Style.textCaption, 2)
                    sourceSize: Qt.size(16, 16)
                }
            }
            Column {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: 1
                Text {
                    width: parent.width
                    text: qsTr("Fades")
                    color: Style.textCaption
                    font.pixelSize: Style.fontSmall
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    text: audioSlot.adjusted ? qsTr("Timing adjusted") : qsTr("Output Default")
                    color: audioSlot.adjusted ? Style.textBright : Style.textSoft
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
            id: tileHover
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: audioSlot.audioDialog.openFor(audioSlot.outputId, audioSlot.outputName)
        }
    }
}
