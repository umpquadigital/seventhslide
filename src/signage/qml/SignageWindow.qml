import QtQuick
import SeventhSlide

// A signage machine's own window, over its whole screen, under what it plays.
// Nothing on it can be worked: the machine is set up from the library's editors
// and by its commands (``seventhslide --signage``).
Window {
    id: root

    required property MachineController machine

    visible: true
    visibility: Window.FullScreen
    color: "black"
    title: qsTr("SeventhSlide Signage")

    MachineScreen {
        anchors.fill: parent
        visible: !root.machine.playing || root.machine.pairingCode.length > 0
                 || root.machine.installing.length > 0
        machine: root.machine
    }

    // Nothing on it to point at: no pointer over it.
    Item {
        anchors.fill: parent

        HoverHandler {
            cursorShape: Qt.BlankCursor
        }
    }
}
