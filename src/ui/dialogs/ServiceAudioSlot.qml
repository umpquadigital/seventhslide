pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// One output's audio fades in Service Settings' Themes page, beside its media
// theme: headed Audio, a tile as a theme's is (PickTile) saying Timing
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

    PickTile {
        objectName: "serviceAudioSlot"
        width: parent.width
        label: qsTr("Fades")
        name: audioSlot.adjusted ? qsTr("Timing adjusted") : qsTr("Output Default")
        nameInk: audioSlot.adjusted ? Style.textBright : Style.textSoft
        onClicked: audioSlot.audioDialog.openFor(audioSlot.outputId, audioSlot.outputName)

        Image {
            anchors.centerIn: parent
            width: 16
            height: 16
            source: Icons.url("audio", audioSlot.adjusted ? Style.textSoft : Style.textCaption, 2)
            sourceSize: Qt.size(16, 16)
        }
    }
}
