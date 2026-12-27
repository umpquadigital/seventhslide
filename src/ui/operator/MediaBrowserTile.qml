import QtQuick
import SeventhSlide

// One entry of a MediaBrowser in icons view: a tile, its preview over its
// caption. Its height is MediaBrowser.iconTileH, which adds up its parts.
MediaBrowserItem {
    id: tile
    /// The icon grid's preview height, and the height of a caption line, which
    /// every tile lays its lines out at, so a row's names start level.
    required property int previewH
    required property int captionLineH
    /// The preview's inset from the tile's top and sides.
    readonly property int inset: 3
    clip: true
    border.width: (tile.selected || tile.hovered || tile.dropHere) ? 1 : 0
    border.color: (tile.selected || tile.dropHere) ? Style.listAccentSel : Style.listAccentHover

    thumbWell.x: tile.inset
    thumbWell.y: tile.inset
    thumbWell.width: tile.width - 2 * tile.inset
    thumbWell.height: tile.previewH
    pictureSize: Qt.size(tile.width * 2, tile.previewH * 2)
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
        anchors.topMargin: 3
        // An ellipsis keeps clear of the border.
        leftPadding: 2
        rightPadding: 2
        lineHeightMode: Text.FixedHeight
        lineHeight: tile.captionLineH
        horizontalAlignment: Text.AlignHCenter
        text: tile.kind === "parent" ? ".." : tile.name
        textFormat: Text.PlainText
        color: Style.text
        font.pixelSize: Style.fontCaption
        elide: Text.ElideRight
        maximumLineCount: 2
        wrapMode: Text.Wrap
    }
}
