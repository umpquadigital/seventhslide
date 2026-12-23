import QtQuick
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect
import "../js/Reorder.js" as Reorder

// How a media tab's entries move (MediaBrowser, built on this): a drag of the
// selection into a folder, up to the parent, or to another place among its
// siblings, with the drop markers, the ghost and the edge auto-scroll; or out
// of the library, to the service or a stack's tab.
MediaBrowserActions {
    id: root
    /// The views the entries show in, as MediaBrowser makes them.
    property ListView entryList: null
    property GridView entryGrid: null
    /// The view showing.
    readonly property Flickable shownView: root.iconsMode ? root.entryGrid : root.entryList

    /// Where a drop would go: into this entry (a folder's id, or "parent"),
    /// or beside the sibling that ``dropInsertKey`` names, as
    /// "kind:id:before" or "kind:id:after".
    property var dropHighlightId: null
    property string dropInsertKey: ""
    /// What a press may drag: ``{files, folders, fileIds, name}``, ``name``
    /// the pressed entry's; null with no press.
    property var pendingMove: null
    /// An entry is being dragged (the row press's ``libDragging``).
    readonly property bool dragging: root.libDragging
    property string dragGhostLabel: ""
    /// Edge auto-scroll while dragging (list + icon grid).
    readonly property real dragScrollEdge: 36
    readonly property real dragScrollStep: 14
    property int dragScrollDir: 0  // -1 up, 0 none, +1 down
    /// Cursor position in root coords (stable while content scrolls under a held drag).
    property real dragPointerRootX: 0
    property real dragPointerRootY: 0

    function marqueeStarting() {
        root.interacted()
        root.selectedParent = false
        root.libDragging = false
        root.pendingMove = null
        if (root.serviceHost && root.serviceHost.libAddDragActive)
            root.serviceHost.cancelLibAddDrag()
    }

    // An entry's press (MediaBrowserEntryArea): its drag moves entries here,
    // or carries them out. ``item`` is the entry's press.
    function rowDragMoved(item, mx, my) {
        root.updateDragAt(item, mx, my, root.pendingMove ? root.pendingMove.name : "")
    }
    function rowCanceled() {
        root.clearDrag()
    }

    /// Keep the entry at ``row`` of the view showing made while it is held
    /// (-1: none). It is the view's current one: a view keeps its current
    /// item made, so a drag that scrolls it far out of view still has its
    /// mouse.
    function holdRow(row) {
        root.entryGrid.currentIndex = root.iconsMode ? row : -1
        root.entryList.currentIndex = root.iconsMode ? -1 : row
    }

    /// A press on the entry at ``row`` that may become a drag.
    function beginDragFrom(kind, entryId, filename, row) {
        const name = row >= 0 ? String(MultiSelect.modelValue(root.browserModel, row,
                                                              MediaBrowserModel.NameRole) || "")
                              : ""
        root.holdRow(row)
        root.dragGhostLabel = ""
        root.setDrop(null, "")
        if (kind === "file") {
            if (root.isItemLibrary) {
                if (!root.isSelected("file", entryId, ""))
                    root.selectItem(entryId, false)
            } else if (!root.isSelected("file", -1, filename)) {
                root.selectFile(filename, false)
            }
        } else if (kind === "folder") {
            if (!root.isSelected("folder", entryId, ""))
                root.selectFolder(entryId, false)
        }
        const folders = root.selectedFolderIds
        if (root.isItemLibrary) {
            const ids = root.selectedItemIds
            root.pendingMove = {
                files: [],
                folders: folders.slice(),
                fileIds: ids.length ? ids : (kind === "file" ? [entryId] : []),
                name: name
            }
        } else {
            const files = root.selectedFilenames
            const list = files.length ? files : (kind === "file" && filename ? [filename] : [])
            root.pendingMove = {
                files: list,
                folders: folders.length ? folders : (kind === "folder" ? [entryId] : []),
                fileIds: root.fileIdsForFilenames(list),
                name: name
            }
        }
    }

    /// Arm the drop out of the library (to the service, or to a stack's tab)
    /// only while the pointer is over the service list (or collapsed header)
    /// or a stack's tab. Clicks and in-library reorders must not flash a
    /// service ghost.
    function hoverServiceAddFrom(mapItem, mx, my, label) {
        if (!root.serviceHost || !root.show)
            return false
        // Where first, then what.
        const overStack = root.serviceHost.stackTabAt(mapItem, mx, my).length > 0
        const at = !overStack && root.show.rundown.open
                 ? root.serviceHost.serviceDropIndexAt(mapItem, mx, my) : -1
        const payload = overStack || at >= 0 ? root.serviceAddPayload() : null
        if (!payload || (overStack && !root.serviceHost.stackSendable(payload))) {
            if (root.serviceHost.libAddDragActive)
                root.serviceHost.cancelLibAddDrag()
            return false
        }
        const text = (label && String(label).length) ? label
                   : (root.dragGhostLabel.length ? root.dragGhostLabel
                      : root.serviceAddLabel(payload))
        // Over a tab, a collapsed Service panel stays shut: opening it
        // would move the tabs from under the pointer.
        if (!root.serviceHost.libAddDragActive)
            root.serviceHost.beginLibAddDrag(payload, text, 16, 16, !overStack)
        else {
            root.serviceHost.libAddPayload = payload
            root.serviceHost.libAddLabel = text
            if (!overStack)
                root.serviceHost.requestServiceDrop()
        }
        root.serviceHost.updateLibAddDragFrom(mapItem, mx, my)
        return true
    }

    function setDrop(highlightId, insertKey) {
        root.dropHighlightId = highlightId
        root.dropInsertKey = insertKey
    }

    function clearDrag() {
        root.holdRow(-1)
        root.pendingMove = null
        root.setDrop(null, "")
        root.libDragging = false
        root.dragGhostLabel = ""
        root.dragScrollDir = 0
        if (root.serviceHost && root.serviceHost.libAddDragActive)
            root.serviceHost.cancelLibAddDrag()
        if (root.marqueeActive)
            root.entrySelection.endMarquee()
    }

    function updateDragScrollFromRoot() {
        const view = root.shownView
        if (!view || !root.dragging) {
            root.dragScrollDir = 0
            return
        }
        const p = root.mapToItem(view, root.dragPointerRootX, root.dragPointerRootY)
        if (p.x < -8 || p.x > view.width + 8 || p.y < -8 || p.y > view.height + 8) {
            root.dragScrollDir = 0
            return
        }
        const prev = root.dragScrollDir
        if (p.y < root.dragScrollEdge)
            root.dragScrollDir = -1
        else if (p.y > view.height - root.dragScrollEdge)
            root.dragScrollDir = 1
        else
            root.dragScrollDir = 0
        // First step immediately when entering an edge zone.
        if (root.dragScrollDir !== 0 && prev === 0)
            root.applyDragScrollStep()
    }

    function applyDragScrollStep() {
        if (!root.dragging || root.dragScrollDir === 0)
            return
        const view = root.shownView
        if (!view)
            return
        // Within the content, which may start short of 0 or past it.
        const maxY = Math.max(0, view.contentHeight - view.height)
        if (maxY <= 0)
            return
        const next = view.contentY + root.dragScrollDir * root.dragScrollStep
        const clamped = Math.max(view.originY, Math.min(view.originY + maxY, next))
        if (Math.abs(clamped - view.contentY) < 0.5)
            return
        view.contentY = clamped
        // Keep drop markers current under a held cursor while content moves.
        root.refreshDragHover()
    }

    function refreshDragHover() {
        if (!root.pendingMove || !root.dragging)
            return
        const mx = root.dragPointerRootX
        const my = root.dragPointerRootY
        root.placeGhost(mx, my)

        if (root.hoverServiceAddFrom(root, mx, my, root.dragGhostLabel)) {
            root.setDrop(null, "")
            dragGhost.hide()
            root.dragScrollDir = 0
            return
        }
        root.updateDropHighlightAt(root, mx, my)
    }

    function updateDropHighlightAt(mapItem, mx, my) {
        const hit = root.hitTestDropTarget(mapItem, mx, my)
        const move = root.pendingMove
        if (hit?.kind === "parent")
            root.setDrop("parent", "")
        // A folder at another's edge goes beside it; all else over a folder
        // goes into it.
        else if (hit?.kind === "folder" && hit.edge !== "on" && move.folders.length)
            root.setDrop(null, "folder:" + hit.entryId + ":" + hit.edge)
        else if (hit?.kind === "folder")
            root.setDrop(hit.entryId, "")
        else if (hit?.kind === "file" && (move.files.length || move.fileIds.length)
                 && (root.isItemLibrary || root.currentFolderId >= 0))
            root.setDrop(null, "file:" + hit.entryId + ":" + (hit.edge === "after" ? "after" : "before"))
        else
            root.setDrop(null, "")
    }

    /// The entry among ``items`` (tiles or list rows) at ``p``, in their
    /// parent's coordinates, with where on it a drop lands: "before", "on"
    /// or "after". Null over none.
    function entryAt(items, p) {
        for (let i = 0; i < items.length; ++i) {
            const c = items[i]
            if (!c || !c.visible || c.width <= 0 || c.height <= 0)
                continue
            if (c.kind === undefined)
                continue
            if (p.x >= c.x && p.x < c.x + c.width && p.y >= c.y && p.y < c.y + c.height) {
                const edge = (p.y - c.y) < c.height * 0.35 ? "before"
                             : ((p.y - c.y) > c.height * 0.65 ? "after" : "on")
                return { kind: c.kind, entryId: c.entryId, filename: c.filename || "",
                         edge: edge }
            }
        }
        return null
    }

    /// The entry of the view showing at (``mx``, ``my``) in ``mapItem``, as
    /// entryAt() gives it.
    function hitTestDropTarget(mapItem, mx, my) {
        const view = root.shownView
        return root.entryAt(view.contentItem.children, mapItem.mapToItem(view.contentItem, mx, my))
    }

    function updateDragAt(mapItem, mx, my, label) {
        if (!root.pendingMove)
            return
        root.libDragging = true
        if (!root.dragGhostLabel.length) {
            const n = root.selectedEntryCount
            root.dragGhostLabel = n > 1 ? qsTr("%n item(s)", "", n) : label
        }
        const g = mapItem.mapToItem(root, mx, my)
        root.dragPointerRootX = g.x
        root.dragPointerRootY = g.y
        root.placeGhost(g.x, g.y)

        if (root.hoverServiceAddFrom(mapItem, mx, my, label)) {
            root.setDrop(null, "")
            root.dragScrollDir = 0
            // Hide local ghost while the service host ghost tracks the cursor.
            dragGhost.hide()
            return
        }

        root.updateDragScrollFromRoot()
        root.updateDropHighlightAt(root, g.x, g.y)
    }

    /// ``orderedIds`` with ``movingIds`` moved as a block to the ``edge``
    /// ("before" or "after") of ``targetId``; null when the target is not
    /// there or is itself moving, or nothing moves.
    function reorderIdsMoving(orderedIds, movingIds, targetId, edge) {
        const target = Number(targetId)
        const at = orderedIds.map(Number).indexOf(target)
        if (at < 0 || movingIds.some(id => Number(id) === target))
            return null
        return Reorder.movedBlock(orderedIds, movingIds, edge === "after" ? at + 1 : at)
    }

    function applyReorderDrop(insertKey) {
        if (!root.browserModel)
            return false
        const [kind, targetId, edge] = insertKey.split(":")
        const moving = kind === "folder" ? root.pendingMove.folders : root.pendingMove.fileIds
        const next = root.reorderIdsMoving(root.browserModel.entryIds(kind), moving, targetId, edge)
        if (!next)
            return false
        if (kind === "folder")
            root.library.reorderFolders(root.currentFolderId, next)
        else
            root.library.reorderItems(root.currentFolderId, next)
        root.clearSelection()
        return true
    }

    function applyDropOn(targetKind, targetEntryId) {
        if (!root.session || !root.pendingMove)
            return
        let dest = -1
        if (targetKind === "parent") {
            dest = root.library.folderParentId()
        } else if (targetKind === "folder") {
            dest = Number(targetEntryId)
            if (isNaN(dest))
                return
        } else {
            return
        }

        const folders = root.pendingMove.folders
        // Each library keys its rows its own way: media files by name.
        const items = root.isItemLibrary ? root.pendingMove.fileIds : root.pendingMove.files
        if ((!items.length && !folders.length) || folders.includes(dest))
            return
        if (items.length)
            root.reportActionError(qsTr("Could not move"), root.library.moveItems(items, dest))
        for (const id of folders)
            root.library.moveFolder(id, dest)
        root.clearSelection()
    }

    /// The press of ``mapItem`` ended at (``mx``, ``my``) in it: a drop
    /// while dragging. ``live``: Shift was held (a stack's tab takes it live).
    function rowReleased(mapItem, mx, my, live) {
        if (!root.dragging) {
            root.clearDrag()
            return
        }
        // Library -> service (or a stack's tab) takes priority when the drop
        // is over the service list or the tab.
        if (root.serviceHost && root.serviceHost.libAddDragActive) {
            if (root.serviceHost.finishLibAddDragFrom(mapItem, mx, my, live)) {
                root.clearDrag()
                return
            }
        }
        // Where it is let go, read while the row held is still made (it may
        // be ``mapItem``); then the row and the drag are let go before the
        // rows change, so the view, moving again, keeps its rows close up
        // (ListInsertGuard).
        const hit = root.hitTestDropTarget(mapItem, mx, my)
        root.holdRow(-1)
        root.libDragging = false
        if (root.dropInsertKey && root.dropInsertKey.length) {
            if (root.applyReorderDrop(root.dropInsertKey)) {
                root.clearDrag()
                root.shownView.cancelFlick()
                return
            }
        }
        if (hit && (hit.kind === "folder" || hit.kind === "parent"))
            root.applyDropOn(hit.kind, hit.entryId)
        else if (root.dropHighlightId === "parent")
            root.applyDropOn("parent", -1)
        else if (root.dropHighlightId !== null && root.dropHighlightId !== undefined)
            root.applyDropOn("folder", root.dropHighlightId)
        root.clearDrag()
        root.shownView.cancelFlick()
    }

    /// Whether a drop now goes into the entry ``kind`` ``entryId``: the
    /// parent row, or a folder.
    function dropsInto(kind, entryId) {
        return kind === "parent" ? root.dropHighlightId === "parent"
                                 : kind === "folder" && root.dropHighlightId === entryId
    }

    function insertMarkerFor(kind, entryId, edge) {
        if (!root.dropInsertKey.length)
            return false
        return root.dropInsertKey === (kind + ":" + entryId + ":" + edge)
    }

    Timer {
        id: dragScrollTimer
        interval: 16
        repeat: true
        running: root.dragging && root.dragScrollDir !== 0
        onTriggered: root.applyDragScrollStep()
    }

    /// Put the ghost's middle under the pointer, at (x, y) in the browser.
    function placeGhost(x, y) {
        const p = root.mapToItem(dragGhost.parent, x, y)
        dragGhost.x = p.x - dragGhost.width / 2
        dragGhost.y = p.y - dragGhost.height / 2
    }

    // What follows the pointer while entries move here; the Service panel's
    // takes over while they are over the service or a stack's tab.
    DragGhost {
        id: dragGhost
        visible: root.dragging
        width: Math.min(root.iconsMode ? root.entrySelection.tileWidth : 200, Math.max(80, root.width - 16))
        label: root.dragGhostLabel
    }
}
