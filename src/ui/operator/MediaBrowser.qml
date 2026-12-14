pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// The library's Freeform, Videos, Images, Audio and Browser tabs: a folder
// browser over one kind of entry, shown as a list or as icons. It is built in
// layers, each on the one before: the entries and their selection
// (MediaBrowserEntries), the toolbar's actions (MediaBrowserActions), the
// moves (MediaBrowserMove), and here the views.
MediaBrowserMove {
    id: root
    list: listView
    grid: iconGrid

    // What the list or the icon view says with nothing to show.
    component EmptyNote: Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: 24
        z: 1
        color: Style.textMuted
        font.pixelSize: Style.fontUi
    }

    entrySelection.view: root.iconsMode ? iconGrid : listView
    entrySelection.tileColumns: root.iconsMode ? iconGrid.columns : 0
    entrySelection.tileWidth: iconGrid.tileW
    entrySelection.tileHeight: root.iconTileH

    readonly property int rowHeight: Style.listRowH
    readonly property int listThumbW: 40
    readonly property int listThumbH: 22
    /// Minimum icon tile width. Column count is taken from the full
    /// Flickable width so a scrollbar gutter cannot drop a column (same
    /// approach as the controller image gallery). Tiles then stretch to
    /// fill the inner row.
    readonly property int iconMinTileW: 80
    readonly property int iconGap: 6
    /// One line of a tile's caption. Every tile lays its lines out at this
    /// height, so all are the same height and a row's names start level.
    readonly property int iconCaptionLineH: Math.ceil(captionMetrics.lineSpacing)
    /// An icon tile's height (MediaBrowserTile): its inset, its preview, the
    /// space above its caption, two caption lines and the space below them.
    readonly property int iconTileH: 3 + (iconGrid ? iconGrid.previewH : 0) + 3
                                     + 2 * root.iconCaptionLineH + 5

    FontMetrics {
        id: captionMetrics
        font.pixelSize: Style.fontCaption
    }

    /// Browser tiles have their own solid glyphs (tile/folder, tile/video, ...).
    function iconSvg(kind, ink) {
        return Icons.url("tile/" + kind, ink)
    }

    function fileGlyphKind() {
        return root.kindText.glyph
    }

    /// Rows the view showing has. A view's ``count`` follows the model as it
    /// changes, which a ``rowCount()`` call in a binding does not.
    readonly property int shownCount: root.iconsMode ? iconGrid.count : listView.count
    /// Nothing to show: no rows, or in a folder only the ".." row (which is
    /// left out while searching).
    readonly property bool showsNothing: root.shownCount === 0
                                         || (root.shownCount === 1 && !root.atRoot
                                             && !root.search.trim().length)
    readonly property string emptyText: root.search.trim().length > 0
                                        ? qsTr("Nothing matches your search.")
                                        : root.atRoot ? root.kindText.emptyRoot
                                                      : root.kindText.emptyFolder

    Item {
        anchors.fill: parent
        clip: true

        ListView {
            id: listView
            anchors.fill: parent
            visible: !root.iconsMode
            clip: true
            model: root.browserModel
            spacing: Style.listGap
            interactive: !root.dragging && !root.marqueeActive
            boundsBehavior: Flickable.StopAtBounds
            // The browser's keys are its own; the current row is only the
            // one a drag holds (holdRow).
            keyNavigationEnabled: false
            highlightFollowsCurrentItem: false
            currentIndex: -1
            // A model given once the view is made makes its first row current.
            onModelChanged: currentIndex = -1
            ScrollBar.vertical: AppScrollBar {}
            delegate: MediaBrowserRow {
                browser: root
            }
            ListInsertGuard {
                view: listView
            }
            EmptyNote {
                visible: root.showsNothing
                text: root.emptyText
            }

            MarqueeRect {
                view: listView
                selection: root.entrySelection
            }
        }

        // The tiles, made as they scroll into view. Each cell is a tile and
        // the gap after it, across and down.
        GridView {
            id: iconGrid
            anchors.fill: parent
            // GridView fits as many cells as its width holds, each a tile and
            // the gap after it. Without a gutter to take the last tile's gap,
            // the view runs that gap and a pixel past the edge (clipped).
            anchors.rightMargin: Style.scrollGutter(iconGrid) > root.iconGap
                                 ? 0 : -(root.iconGap + 1)
            visible: root.iconsMode
            clip: true
            // The list view's rows are not made as tiles too.
            model: root.iconsMode ? root.browserModel : null
            boundsBehavior: Flickable.StopAtBounds
            interactive: !root.dragging && !root.marqueeActive
            // The browser's keys are its own; the current tile is only the
            // one a drag holds (holdRow).
            keyNavigationEnabled: false
            highlightFollowsCurrentItem: false
            currentIndex: -1
            // A model given once the view is made makes its first tile current.
            onModelChanged: currentIndex = -1
            ScrollBar.vertical: AppScrollBar {}
            /// The width shown: the view's, less what it runs past the edge.
            readonly property real shownW: parent ? parent.width : 0
            // Column count from the full viewport so reserving a gutter
            // only narrows cells - it cannot wrap 4 columns down to 3.
            readonly property int columns: Math.max(1, Math.floor(
                                                        (shownW + root.iconGap)
                                                        / (root.iconMinTileW + root.iconGap)))
            readonly property real tileW: Math.max(
                                              1, (shownW - Style.scrollGutter(iconGrid)
                                                  - root.iconGap * (columns - 1)) / columns)
            readonly property int previewH: {
                const fullCellW = Math.max(1, (shownW - root.iconGap * (columns - 1)) / columns)
                return Math.round(fullCellW * 9 / 16)
            }
            cellWidth: tileW + root.iconGap
            cellHeight: root.iconTileH + root.iconGap
            delegate: MediaBrowserTile {
                browser: root
                cellW: iconGrid.tileW
                previewH: iconGrid.previewH
            }
            // Where the note centres: the tiles' extent, as wide as they run.
            // Over the tiles, as a view's tiles stand at z 1.
            Item {
                z: 2
                width: iconGrid.shownW - Style.scrollGutter(iconGrid)
                height: Math.max(0, iconGrid.contentHeight - root.iconGap)
                EmptyNote {
                    visible: root.showsNothing
                    text: root.emptyText
                }
            }

            MarqueeRect {
                view: iconGrid
                selection: root.entrySelection
            }
        }
    }
}
