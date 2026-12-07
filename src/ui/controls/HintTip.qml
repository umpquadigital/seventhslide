pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// The tip a control shows while the pointer rests on it: ``text`` in a small
// menu-faced box under ``target``, or over it where there is no room below,
// after Style.hintDelay. It is drawn on the window's overlay, so a panel that
// clips cannot cut it, and it takes no input, so it never stands in the way
// of a click. A press puts it away until the pointer leaves, so it never
// covers what the press opened. Nothing of it is made until it is ``shown``.
//
//   HintTip { text: qsTr("Delete"); shown: area.containsMouse; down: area.pressed }
Loader {
    id: hint

    property string text: ""
    /// The pointer rests on the target.
    property bool shown: false
    /// The target is pressed, or has its menu open.
    property bool down: false
    /// What it describes: by default, the item it sits in.
    property Item target: parent
    /// Pressed since the pointer came.
    property bool _spent: false

    active: hint.shown && !hint.down && !hint._spent && hint.text.length > 0 && !!hint.target
            && !!hint.Overlay.overlay

    onDownChanged: {
        if (hint.down)
            hint._spent = true
    }
    onShownChanged: {
        if (!hint.shown)
            hint._spent = false
    }

    sourceComponent: Rectangle {
        id: tip

        /// Where the tip goes, as the target stands when it shows: under it,
        /// centred, over it where the window has no room below, and inside the
        /// window's edges.
        function place() {
            const room = tip.parent
            const at = hint.target.mapToItem(room, 0, 0)
            const below = at.y + hint.target.height + tip.gap
            tip.x = Math.max(tip.gap, Math.min(room.width - tip.width - tip.gap,
                                               Math.round(at.x + (hint.target.width - tip.width) / 2)))
            tip.y = below + tip.height <= room.height - tip.gap
                    ? below : Math.max(tip.gap, at.y - tip.height - tip.gap)
        }

        readonly property int gap: 4

        parent: hint.Overlay.overlay
        z: Style.hintZ
        enabled: false
        visible: false
        width: label.implicitWidth + 12
        height: label.implicitHeight + 6
        radius: Style.radiusSmall
        color: Style.menuBg
        border.color: Style.menuEdge

        Text {
            id: label
            anchors.centerIn: parent
            text: hint.text
            color: Style.text
            font.pixelSize: Style.fontSmall
            textFormat: Text.PlainText
        }

        Timer {
            interval: Style.hintDelay
            running: true
            onTriggered: {
                tip.place()
                tip.visible = true
            }
        }
    }
}
