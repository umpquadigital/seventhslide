import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import SeventhSlide

// A row being dragged, under the pointer: a rundown row, or what a library
// tab carries out or moves among its folders. It sits on the window, so it
// shows over every panel the drag crosses (a panel clips its contents). The
// drag places it (ReorderDrag.placeGhost) and ``hide``s it.
Rectangle {
    id: ghost
    /// What it says, and before it the row's number (0: none) and icon (an
    /// image; "": none).
    property string label: ""
    property int rank: 0
    property url iconSource: ""
    /// The row's face: live, a divider (its label as a section title), or
    /// marked with the override dot.
    property bool live: false
    property bool divider: false
    property bool marked: false

    /// Out of sight until it is placed again.
    function hide() {
        ghost.x = -10000
        ghost.y = -10000
    }

    parent: Window.window ? Window.window.contentItem : parent
    x: -10000
    y: -10000
    z: 2000
    height: ghost.divider ? 26 : Style.listRowH
    radius: Style.radiusSmall
    opacity: 0.92
    color: ghost.divider ? Style.dividerRow : (ghost.live ? Style.liveRow : Style.panelRowSel)
    border.width: 1
    border.color: Style.accent

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: ghost.divider ? 8 : 10
        anchors.rightMargin: 10
        spacing: 6

        Text {
            visible: !ghost.divider && ghost.rank > 0
            text: ghost.rank + "."
            color: ghost.live ? Style.textStrong : Style.textMuted
            font.pixelSize: Style.fontBody
        }
        Image {
            visible: !ghost.divider && ghost.iconSource.toString().length > 0
            Layout.preferredWidth: 14
            Layout.preferredHeight: 14
            source: ghost.iconSource
            sourceSize: Qt.size(14, 14)
            smooth: true
            asynchronous: false
            cache: true
        }
        SectionTitle {
            visible: ghost.divider
            Layout.fillWidth: true
            title: ghost.label
        }
        Text {
            visible: !ghost.divider
            Layout.fillWidth: true
            text: ghost.label
            color: ghost.live ? Style.textStrong : Style.text
            font.pixelSize: Style.fontUi
            elide: Text.ElideRight
        }
        Text {
            visible: !ghost.divider && ghost.marked
            text: "●"
            color: Style.overrideDot
            font.pixelSize: Style.fontMicro
        }
    }
}
