import QtQuick
import QtQuick.Window
import SeventhSlide

// A signage machine's own window, over its whole screen, under what it plays.
// While it plays nothing, before it belongs to a library or after, or as an
// update is installed, it says so and how it is added or sent something
// (MachineScreen). Ctrl+Alt+S opens its
// status screen, whose controls wait for its PIN, and closes it again,
// locking them.
//
// The status screen is a window of its own, shown anew each time it opens:
// a window just shown comes over the others on its screen, outputs playing
// there included, and takes the keys, on every system. Raising a window
// already shown is the compositor's to refuse under Wayland, and one that
// shows a single window on each screen shows the newest.
Window {
    id: root

    required property MachineController machine
    /// The status screen is open.
    readonly property bool statusOpen: statusWindow.visible
    /// Its window, for what the program does to keep it over the outputs
    /// (run.cpp).
    readonly property Window statusScreenWindow: statusWindow

    visible: true
    visibility: Window.FullScreen
    color: "black"
    title: qsTr("SeventhSlide Signage")

    function closeStatus() {
        statusWindow.hide()
    }
    function openStatus() {
        statusWindow.showFullScreen()
        statusWindow.raise()
        statusWindow.requestActivate()
        statusScreen.reset()
    }

    Shortcut {
        sequences: ["Ctrl+Alt+S"]
        context: Qt.ApplicationShortcut
        onActivated: {
            if (root.statusOpen)
                root.closeStatus()
            else
                root.openStatus()
        }
    }

    MachineScreen {
        anchors.fill: parent
        visible: !root.machine.joined || !root.machine.playing.name || root.machine.installing.length > 0
        machine: root.machine
    }

    // Nothing on it to point at: no pointer over it.
    Item {
        anchors.fill: parent

        HoverHandler {
            cursorShape: Qt.BlankCursor
        }
    }

    Window {
        id: statusWindow

        // A window of its own, not one kept over this one: on the same screen.
        transientParent: null
        screen: root.screen
        flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
        visible: false
        color: "black"
        title: qsTr("SeventhSlide Signage Status")

        // However it closes, its controls lock.
        onVisibleChanged: {
            if (!visible)
                root.machine.lock()
        }

        StatusScreen {
            id: statusScreen

            anchors.fill: parent
            machine: root.machine
            onCloseAsked: root.closeStatus()
        }
    }
}
