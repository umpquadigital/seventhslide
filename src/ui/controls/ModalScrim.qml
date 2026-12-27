import QtQuick
import SeventhSlide

// The layer behind a modal dialog or sheet: it takes everything aimed at the
// window underneath. ``clicked`` fires for a left click on the scrim itself;
// the dialog decides whether that closes it. The dialog's card goes above it
// (declared after it, or as a child).
Item {
    id: scrim

    signal clicked()

    /// The dim it paints when it is the window's dimmer; transparent, none.
    property color tint: "transparent"

    function _register() {
        if (scrim.visible)
            Modals.add(scrim)
        else
            Modals.remove(scrim)
    }

    onVisibleChanged: scrim._register()
    Component.onCompleted: scrim._register()
    Component.onDestruction: Modals.remove(scrim)

    Rectangle {
        anchors.fill: parent
        color: scrim.tint
        visible: Modals.dimmer === scrim
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.AllButtons
        cursorShape: Qt.ArrowCursor
        onClicked: function (mouse) {
            if (mouse.button === Qt.LeftButton)
                scrim.clicked()
        }
        onWheel: function (wheel) {
            wheel.accepted = true
        }
    }
}
