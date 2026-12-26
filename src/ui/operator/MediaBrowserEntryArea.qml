import QtQuick
import SeventhSlide

// How one MediaBrowser entry, a list row or an icon tile, takes the mouse: a
// library row's press (LibraryRowPress) whose drag moves the entries
// selected among the browser's folders, or carries them to the service or a
// stack's tab; a double-click opens or plays it. The ".." row selects only
// itself and is not dragged. It also draws the line on the side of the entry
// where a drag would land.
LibraryRowPress {
    id: area
    /// Typed as the layer MediaBrowser is built on, since MediaBrowser makes
    /// this type and Qt refuses the cycle.
    required property MediaBrowserMove browser
    // The entry, as its view's model gives it.
    required property string kind
    required property var entryId
    required property string filename
    required property string name
    required property int index

    libraryTab: area.browser
    selection: area.browser.entrySelection
    key: area.browser.entryKey(area.kind, area.entryId, area.filename)
    canDrag: area.kind !== "parent" && !!area.browser.pendingMove
    activatesAlone: false
    acceptedButtons: Qt.LeftButton
    cursorShape: area.browser.dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor

    onRowPressed: function (mode) {
        if (area.kind === "parent")
            area.browser.selectParent()
        else if (mode !== "toggle" && mode !== "range")
            area.browser.beginDragFrom(area.kind, area.entryId, area.filename, area.index)
    }
    onActivated: function (live) {
        area.browser.activateEntry(area.kind, area.entryId, area.filename, live)
    }

    // Where entries dragged beside this one would land: above it or below it.
    Rectangle {
        readonly property bool below: area.browser.insertMarkerFor(area.kind, area.entryId, "after")
        objectName: "mediaDropLine"
        anchors.left: parent.left
        anchors.right: parent.right
        y: below ? parent.height - height : 0
        height: 2
        visible: below || area.browser.insertMarkerFor(area.kind, area.entryId, "before")
        color: Style.accent
    }
}
