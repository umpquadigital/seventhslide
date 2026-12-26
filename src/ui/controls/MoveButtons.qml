import QtQuick
import SeventhSlide

// Up and Down for the row picked in a table, over its well: ``moved`` says
// which way, -1 for up and 1 for down. They stand first among the table's
// tools, as far apart as the rest.
Row {
    id: buttons

    /// Each button's objectName is this and "Up" or "Down".
    required property string namePrefix
    required property bool canUp
    required property bool canDown
    property string upHint: qsTr("Move up")
    property string downHint: qsTr("Move down")
    /// As AppButton's: a press takes the keyboard, so a field being edited
    /// keeps what it holds before its row moves.
    property bool takesFocus: false
    signal moved(int step)

    spacing: 6

    AppButton {
        objectName: buttons.namePrefix + "Up"
        hint: buttons.upHint
        size: "control"
        takesFocus: buttons.takesFocus
        icon: "up"
        enabled: buttons.canUp
        onClicked: buttons.moved(-1)
    }
    AppButton {
        objectName: buttons.namePrefix + "Down"
        hint: buttons.downHint
        size: "control"
        takesFocus: buttons.takesFocus
        icon: "down"
        enabled: buttons.canDown
        onClicked: buttons.moved(1)
    }
}
