import QtQuick

// Where the pointer presses: all of its parent, with the hand over it, and
// ``containsMouse`` for what lights up under the pointer.
MouseArea {
    anchors.fill: parent
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
}
