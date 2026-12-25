import QtQuick
import SeventhSlide

// A heading inside an AppMenu, in sentence case.
Text {
    width: parent ? parent.width : implicitWidth
    leftPadding: Style.menuInset
    topPadding: 6
    bottomPadding: 4
    color: Style.textCaption
    font.pixelSize: Style.fontCaption
    font.bold: true
}
