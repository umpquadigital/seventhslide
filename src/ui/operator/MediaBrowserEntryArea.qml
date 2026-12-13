import QtQuick
import SeventhSlide

// How one MediaBrowser entry, a list row or an icon tile, takes the mouse: a
// library row's press (LibraryRowPress) whose drag moves the entries
// selected among the browser's folders, or carries them to the service or a
// stack's tab; a double-click opens or plays it. The ".." row selects only
// itself and is not dragged.
LibraryRowPress {
    id: area
    /// Untyped, since MediaBrowser makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var browser // MediaBrowser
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
}
