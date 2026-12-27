import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The bar over a table in a well: its columns' names (TableColumnHead, a
// TableGroove between). It runs edge to edge while the rows below are inset by
// the list's margin (6), so the first and last columns are that much wider
// here; ``rightInset`` keeps clear of the list's scroll bar.
Rectangle {
    id: bar
    default property alias columns: row.data
    property real rightInset: 0

    Layout.fillWidth: true
    implicitHeight: 30
    color: Style.wellHead

    EdgeRule {}
    RowLayout {
        id: row
        anchors.fill: parent
        anchors.rightMargin: bar.rightInset
        anchors.bottomMargin: 1
        spacing: 0
    }
}
