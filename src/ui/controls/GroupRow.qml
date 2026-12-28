import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One row of a GroupList: whatever is declared inside, laid out left to right
// (a tile, a title, a control...), 40 high or taller, with a hairline above
// unless it is the first row. In a reorderable list, ``dropAbove`` /
// ``dropBelow`` draw the line where a dragged row would land, and ``lifted``
// fades the row being dragged.
Rectangle {
    id: row
    default property alias content: layout.data
    property bool dropAbove: false
    property bool dropBelow: false
    property bool lifted: false
    /// The hairline above. A row nested in a Column of its own says itself
    /// whether another is over it.
    property bool ruled: !row.Positioner.isFirstItem

    width: parent ? parent.width : implicitWidth
    implicitWidth: layout.implicitWidth + 22
    implicitHeight: Math.max(Style.groupRowH, layout.implicitHeight + 12)
    color: "transparent"
    opacity: row.lifted ? 0.4 : 1
    z: row.dropAbove || row.dropBelow ? 1 : 0

    EdgeRule {
        atTop: true
        visible: row.ruled
    }
    DropLine {
        visible: row.dropAbove || row.dropBelow
        y: row.dropAbove ? -1 : row.height - 1
        color: Style.focusEdge
    }
    RowLayout {
        id: layout
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 10
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        spacing: 10
    }
}
