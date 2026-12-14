pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// One entry of a MediaBrowser in icons view: a tile, its preview over its
// caption.
Item {
    id: tile
    /// The browser this entry belongs to: its selection, drag and actions.
    /// Typed as the layer MediaBrowser is built on, since MediaBrowser makes
    /// this type and Qt refuses the cycle.
    required property MediaBrowserMove browser
    /// The icon grid's cell width, its cell height less the gap, its preview
    /// height and the height of a caption line, which every tile lays its
    /// lines out at, so all are the same height and a row's names start
    /// level.
    required property real cellW
    required property int cellH
    required property int previewH
    required property int captionLineH
    required property string kind
    required property var entryId
    required property string name
    required property string filename
    required property int count
    required property string thumbUrl
    required property int index
    /// The preview's inset from the tile's top and sides.
    readonly property int inset: 3
    /// The caption under it: its lines, its inset within the tile's (so an
    /// ellipsis keeps clear of the border) and the space above and below it.
    readonly property int captionLines: 2
    readonly property int captionPadX: 2
    readonly property int captionGap: 3
    readonly property int captionPadBottom: 5
    width: tile.cellW
    // Its parts, as the browser adds them up for the icon grid's cells.
    height: tile.cellH
    readonly property bool selected: tile.kind === "parent"
        ? tile.browser.selectedParent
        : tile.browser.isSelected(tile.kind, tile.entryId, tile.filename)
    readonly property bool dropHere: tile.browser.dropsInto(tile.kind, tile.entryId)

    Rectangle {
        anchors.fill: parent
        radius: Style.radiusSmall
        clip: true
        color: tile.dropHere ? Style.panelRowSelHover
             : Style.panelRowBg(tile.selected, tileHover.containsMouse)
        border.width: (tile.selected || tileHover.containsMouse || tile.dropHere) ? 1 : 0
        border.color: (tile.selected || tile.dropHere)
                      ? Style.listAccentSel
                      : (tileHover.containsMouse ? Style.listAccentHover : "transparent")

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 2
            z: 5
            visible: tile.browser.insertMarkerFor(tile.kind, tile.entryId, "before")
            color: Style.accent
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 2
            z: 5
            visible: tile.browser.insertMarkerFor(tile.kind, tile.entryId, "after")
            color: Style.accent
        }

        Column {
            anchors.fill: parent
            anchors.leftMargin: tile.inset
            anchors.rightMargin: tile.inset
            anchors.topMargin: tile.inset
            spacing: tile.captionGap
            Item {
                width: parent.width
                height: tile.previewH
                Rectangle {
                    anchors.fill: parent
                    radius: 2
                    color: Style.thumbWell
                    clip: true

                    Image {
                        id: tileThumb
                        anchors.fill: parent
                        visible: status === Image.Ready
                        source: tile.kind === "file" ? tile.thumbUrl : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: true
                        sourceSize: Qt.size(tile.cellW * 2, tile.previewH * 2)
                    }
                    // The glyph until the thumbnail is in, and in its place
                    // when there is none (sound, or a file that cannot be read).
                    Image {
                        anchors.centerIn: parent
                        visible: tileThumb.status !== Image.Ready
                        width: Math.min(28, parent.height - 6)
                        height: width
                        source: {
                            if (tile.kind === "parent")
                                return Icons.url("tile/parent", Style.parentGlyph)
                            if (tile.kind === "folder")
                                return Icons.url("tile/folder", Style.folderInk)
                            return Icons.url("tile/" + tile.browser.kindText.glyph, Style.textCaption)
                        }
                        fillMode: Image.PreserveAspectFit
                        cache: true
                        sourceSize: Qt.size(28, 28)
                    }
                    // A file not here yet says where it is.
                    ArrivalMark {
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        anchors.margins: 4
                        maxWidth: parent.width - 8
                        arrival: tile.kind === "file" ? tile.browser.arrivalOf(tile.filename) : ({})
                    }
                }
            }
            // Up to two lines, broken at words (or inside a word too long for
            // a line), the second ending in an ellipsis when the name is cut;
            // top-aligned, so a row's names start level whether they take one
            // line or two.
            Text {
                width: parent.width
                leftPadding: tile.captionPadX
                rightPadding: tile.captionPadX
                lineHeightMode: Text.FixedHeight
                lineHeight: tile.captionLineH
                horizontalAlignment: Text.AlignHCenter
                text: tile.kind === "parent" ? ".." : tile.name
                color: Style.text
                font.pixelSize: Style.fontCaption
                elide: Text.ElideRight
                maximumLineCount: tile.captionLines
                wrapMode: Text.Wrap
            }
        }

        MediaBrowserEntryArea {
            id: tileHover
            browser: tile.browser
            kind: tile.kind
            entryId: tile.entryId
            filename: tile.filename
            name: tile.name
            index: tile.index
        }
    }
}
