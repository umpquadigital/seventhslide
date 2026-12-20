import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A table cell that says yes with a check in its middle, and no with
// nothing: a column of a state the row is in, not one it sets.
Item {
    id: cell
    property bool checked: false
    /// What a check in it says, to a screen reader: its column's name.
    property string accessibleName: ""

    Accessible.role: Accessible.StaticText
    Accessible.name: cell.accessibleName
    Accessible.ignored: !cell.checked

    Layout.fillHeight: true

    Image {
        visible: cell.checked
        anchors.centerIn: parent
        source: Icons.url("check", Style.text, 2.5)
        sourceSize: Qt.size(14, 14)
    }
}
