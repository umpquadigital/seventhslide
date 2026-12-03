import QtQuick
import SeventhSlide

// What a signage machine shows on its own screen while it plays nothing: the
// logo, a line saying what is next, and under it the machine's name and where
// it is on its network. Linked to no library, how to add it (from Settings ›
// Sync on a computer of the library on its network); while one pairs with
// it, the code to type there. Linked, that no program plays. While an update
// is installed, that instead. An invite made for it elsewhere is given over
// SSH (``seventhslide --signage join``).
Rectangle {
    id: screen

    required property MachineController machine
    readonly property bool pairing: !screen.machine.joined && screen.machine.pairingCode.length > 0

    color: "black"

    Column {
        anchors.centerIn: parent
        width: Math.min(880, parent.width - 96)
        spacing: 18

        Image {
            objectName: "logo"
            anchors.horizontalCenter: parent.horizontalCenter
            // The mark's own proportions, 902 by 626.
            width: 120
            height: Math.round(width * 626 / 902)
            sourceSize: Qt.size(width, height)
            source: "logo.svg"
            Accessible.name: "SeventhSlide"
        }
        Item {
            width: 1
            height: 6
        }
        Text {
            objectName: "headline"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: screen.machine.installing.length
                  ? qsTr("Updating to SeventhSlide %1…").arg(screen.machine.installing)
                  : screen.machine.joined
                  ? qsTr("No program is playing on this screen.")
                  : screen.pairing ? qsTr("Type this code on %1 to add this screen.").arg(screen.machine.pairingWith)
                                   : qsTr("Pair this screen from SeventhSlide’s Sync settings.")
            color: Style.textStrong
            font.pixelSize: 30
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "pairingCode"
            visible: screen.pairing
            anchors.horizontalCenter: parent.horizontalCenter
            text: screen.machine.pairingCode.slice(0, 3) + " " + screen.machine.pairingCode.slice(3)
            color: Style.textStrong
            font.pixelSize: 64
            font.weight: Font.DemiBold
            font.letterSpacing: 6
        }
        Text {
            objectName: "machineLine"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: [screen.machine.name, screen.machine.hosts.join(", ")].filter(part => part.length > 0).join(" @ ")
            color: Style.textSoft
            font.pixelSize: 18
            wrapMode: Text.Wrap
        }
    }
}
