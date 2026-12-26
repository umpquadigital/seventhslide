import QtQuick
import SeventhSlide

// One entry of a MediaBrowser, which its list row (MediaBrowserRow) and its
// icon tile (MediaBrowserTile) are built on: what the entry is, how it is lit,
// its picture, which they place, and the mouse over all of it. A drag moves
// the entries selected among the browser's folders, or carries them to the
// service or a stack's tab; a double-click opens or plays the entry. The ".."
// row selects only itself and is not dragged.
Rectangle {
    id: entry
    /// The browser this entry belongs to: its selection, drag and actions.
    /// Typed as the layer MediaBrowser is built on, since MediaBrowser makes
    /// this type and Qt refuses the cycle.
    required property MediaBrowserMove browser
    required property string kind
    required property var entryId
    required property string name
    required property string filename
    required property string thumbUrl
    required property int index

    /// The 16:9 well of its picture, a file's thumbnail or a glyph, which the
    /// row or the tile gives its place and size.
    readonly property alias thumbWell: well
    /// The size the thumbnail is loaded at.
    property alias pictureSize: picture.sourceSize
    required property int glyphSize

    readonly property bool selected: entry.kind === "parent"
        ? entry.browser.selectedParent
        : entry.browser.isSelected(entry.kind, entry.entryId, entry.filename)
    readonly property bool dropHere: entry.browser.dropsInto(entry.kind, entry.entryId)
    readonly property alias hovered: area.containsMouse

    radius: Style.radiusSmall
    color: entry.dropHere ? Style.panelRowSelHover
         : Style.panelRowBg(entry.selected, entry.hovered)

    Rectangle {
        id: well
        radius: 2
        color: Style.thumbWell
        clip: true

        Image {
            id: picture
            anchors.fill: parent
            visible: status === Image.Ready
            source: entry.kind === "file" ? entry.thumbUrl : ""
            fillMode: Image.PreserveAspectFit
            asynchronous: true
        }
        // The glyph until the thumbnail is in, and in its place when there is
        // none (a folder, sound, or a file that cannot be read).
        Image {
            anchors.centerIn: parent
            visible: picture.status !== Image.Ready
            width: Math.min(entry.glyphSize, parent.height - 4)
            height: width
            source: {
                if (entry.kind === "parent")
                    return Icons.url("tile/parent", Style.parentGlyph)
                if (entry.kind === "folder")
                    return Icons.url("tile/folder", Style.iconIdle)
                return Icons.url("tile/" + entry.browser.contentType.key, Style.textCaption)
            }
            sourceSize: Qt.size(entry.glyphSize, entry.glyphSize)
        }
    }

    LibraryRowPress {
        id: area
        // Over what the row or the tile shows.
        z: 1
        libraryTab: entry.browser
        key: entry.browser.entryKey(entry.kind, entry.entryId, entry.filename)
        canDrag: entry.kind !== "parent" && !!entry.browser.pendingMove
        activatesAlone: false
        cursorShape: entry.browser.dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor

        onRowPressed: function (mode) {
            if (entry.kind === "parent")
                entry.browser.selectParent()
            else if (mode !== "toggle" && mode !== "range")
                entry.browser.beginDragFrom(entry.index)
        }
        onActivated: function (live) {
            entry.browser.activateEntry(entry.kind, entry.entryId, entry.filename, live)
        }

        // Where entries dragged beside this one would land: above it or below it.
        DropLine {
            objectName: "mediaDropLine"
            atFoot: entry.browser.insertMarkerFor(entry.kind, entry.entryId, "after")
            visible: atFoot || entry.browser.insertMarkerFor(entry.kind, entry.entryId, "before")
        }
    }
}
