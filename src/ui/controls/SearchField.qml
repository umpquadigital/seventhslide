import QtQuick
import SeventhSlide

// A dialog's search box: a DialogField with a magnifier. Escape leaves it.
// (The library panel's search, with its glyph and clear button, is its own.)
DialogField {
    leftInset: 28
    placeholder: qsTr("Search…")
    escapeClearsFocus: true

    Image {
        x: 9
        anchors.verticalCenter: parent.verticalCenter
        width: 12
        height: 12
        source: Icons.url("search", Style.fieldPlaceholder, 2)
        sourceSize: Qt.size(12, 12)
    }
}
