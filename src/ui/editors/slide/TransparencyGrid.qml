import QtQuick
import SeventhSlide

// Display-sized transparency checkerboard. Cell size is in item pixels so the
// grid stays stable while a designer draft image changes resolution (drag).
Image {
    id: root

    property int cellPx: 24
    /// The show whose theme controller gives the grid's URL.
    required property ShowConsole show

    fillMode: Image.Stretch
    asynchronous: false
    cache: false
    smooth: false
    mipmap: false
    sourceSize: Qt.size(Math.max(2, Math.round(width)), Math.max(2, Math.round(height)))
    source: root.show && width > 2 && height > 2 ? root.show.themes.gridUrl(root.cellPx) : ""
}
