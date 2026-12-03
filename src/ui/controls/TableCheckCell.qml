import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A table cell that says yes with a check in its middle, and no with
// nothing: a column of a state the row is in, not one it sets.
Item {
    id: cell
    property bool checked: false

    Layout.fillHeight: true

    Image {
        visible: cell.checked
        anchors.centerIn: parent
        source: Icons.url("check", Style.text, 2.5)
        sourceSize: Qt.size(14, 14)
    }
}
