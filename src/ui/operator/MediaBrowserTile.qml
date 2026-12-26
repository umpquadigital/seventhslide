import QtQuick
import SeventhSlide

// One entry of a MediaBrowser in icons view: a tile, its preview over its
// caption.
MediaBrowserItem {
    id: tile
    /// The icon grid's cell width, its cell height less the gap, its preview
    /// height and the height of a caption line, which every tile lays its
    /// lines out at, so all are the same height and a row's names start
    /// level.
    required property real cellW
    required property int cellH
    required property int previewH
    required property int captionLineH
    /// The preview's inset from the tile's top and sides.
    readonly property int inset: 3
    /// The caption under it: its lines, its inset within the tile's (so an
    /// ellipsis keeps clear of the border) and the space above it.
    readonly property int captionLines: 2
    readonly property int captionPadX: 2
    readonly property int captionGap: 3
    width: tile.cellW
    // Its parts, as the browser adds them up for the icon grid's cells.
    height: tile.cellH
    clip: true
    border.width: (tile.selected || tile.hovered || tile.dropHere) ? 1 : 0
    border.color: (tile.selected || tile.dropHere) ? Style.listAccentSel : Style.listAccentHover

    thumbWell.x: tile.inset
    thumbWell.y: tile.inset
    thumbWell.width: tile.width - 2 * tile.inset
    thumbWell.height: tile.previewH
    pictureSize: Qt.size(tile.cellW * 2, tile.previewH * 2)
    glyphSize: 28

    // A file not here yet says where it is.
    ArrivalMark {
        anchors.left: tile.thumbWell.left
        anchors.bottom: tile.thumbWell.bottom
        anchors.margins: 4
        maxWidth: tile.thumbWell.width - 8
        arrival: tile.kind === "file" ? tile.browser.arrivalOf(tile.filename) : ({})
    }
    // Up to two lines, broken at words (or inside a word too long for a
    // line), the second ending in an ellipsis when the name is cut;
    // top-aligned, so a row's names start level whether they take one line
    // or two.
    Text {
        anchors.left: tile.thumbWell.left
        anchors.right: tile.thumbWell.right
        anchors.top: tile.thumbWell.bottom
        anchors.topMargin: tile.captionGap
        leftPadding: tile.captionPadX
        rightPadding: tile.captionPadX
        lineHeightMode: Text.FixedHeight
        lineHeight: tile.captionLineH
        horizontalAlignment: Text.AlignHCenter
        text: tile.kind === "parent" ? ".." : tile.name
        textFormat: Text.PlainText
        color: Style.text
        font.pixelSize: Style.fontCaption
        elide: Text.ElideRight
        maximumLineCount: tile.captionLines
        wrapMode: Text.Wrap
    }
}
