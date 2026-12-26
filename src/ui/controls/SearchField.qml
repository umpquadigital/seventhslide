import QtQuick
import SeventhSlide

// A dialog's search box: a DialogField with a magnifier. Escape leaves it.
// (The library panel's search, with its glyph and clear button, is its own.)
DialogField {
    leftInset: 28
    placeholder: qsTr("Search…")
    escapeClearsFocus: true

    Glyph {
        x: 9
        anchors.verticalCenter: parent.verticalCenter
        side: 12
        source: Icons.url("search", Style.fieldPlaceholder, 2)
    }
}
