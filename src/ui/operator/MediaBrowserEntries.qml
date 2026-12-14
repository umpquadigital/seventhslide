pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide
import "../js/ListKeys.js" as ListKeys
import "../js/MultiSelect.js" as MultiSelect

// The entries a media tab lists (MediaBrowser, built on this): the kind and
// library it browses, which entries are selected, keyed by kind, what opening
// one does, and what the selection adds to a service. Every tab's
// ``library`` has the same folder calls (FolderLibrary). Media rows are files,
// keyed by filename; Freeform documents and web pages are keyed by id.
LibraryTab {
    id: root
    /// The media kind listed (MediaKind.Image, .Video or .Audio); unused when
    /// ``freeform`` or ``web`` is set.
    property int kind: MediaKind.Image
    /// List the Freeform library instead of a media kind.
    property bool freeform: false
    /// List the Browser tab's web pages instead of a media kind.
    property bool web: false

    searchPlaceholder: root.kindText.searchPlaceholder
    onSearchChanged: {
        if (root.library)
            root.library.setSearch(root.search)
    }

    /// Files, folders and items selected (not the ".." row).
    readonly property int selectedEntryCount: root.selectedFilenames.length
                                              + root.selectedFolderIds.length
                                              + root.selectedItemIds.length

    component EntrySelection: ListSelection {
        keyRole: -1  // keyed by keyOf() below, not by one role
        keyRoles: [MediaBrowserModel.KindRole, MediaBrowserModel.IdRole,
                   MediaBrowserModel.FilenameRole]
        /// An entry's key names its kind: see entryKey().
        function keyOf(row) {
            const e = root.browserEntry(row)
            return e ? root.entryKey(e.kind, e.entryId, e.filename) : null
        }
    }

    marqueeSelection: root.entrySelection

    /// The selected entries, keyed by kind: ``folder:<id>``, ``file:<filename>``,
    /// and ``item:<id>`` for Freeform, whose file rows are keyed by ``entryId``
    /// (``freeform_id``), not filename. Its view is MediaBrowser's.
    readonly property EntrySelection entrySelection: EntrySelection {
        model: root.browserModel
        onChanged: {
            if (keys.length)
                root.selectedParent = false
            root.selectionChanged()
        }
    }
    readonly property var selectedFilenames: root.keysOfKind("file")
    readonly property var selectedFolderIds: root.keysOfKind("folder").map(Number)
    readonly property var selectedItemIds: root.keysOfKind("item").map(Number)
    // The last picked of each kind.
    readonly property string selectedFilename:
        root.selectedFilenames.length ? root.selectedFilenames[root.selectedFilenames.length - 1] : ""
    readonly property var selectedFolderId:
        root.selectedFolderIds.length ? root.selectedFolderIds[root.selectedFolderIds.length - 1] : -1
    readonly property var selectedItemId:
        root.selectedItemIds.length ? root.selectedItemIds[root.selectedItemIds.length - 1] : -1
    /// Visual-only selection for the ".." parent row (double-click still goes up).
    /// Exclusive with entries.
    property bool selectedParent: false

    readonly property int selectionCount: root.selectedEntryCount
                                          + (root.selectedParent ? 1 : 0)

    readonly property bool marqueeActive: root.entrySelection.marqueeActive

    signal selectionChanged()

    readonly property bool isImage: !root.isItemLibrary && root.kind === MediaKind.Image
    readonly property bool isVideo: !root.isItemLibrary && root.kind === MediaKind.Video
    readonly property bool isAudio: !root.isItemLibrary && root.kind === MediaKind.Audio
    readonly property bool isFreeform: root.freeform
    readonly property bool isWeb: root.web
    /// Rows are items of a library keyed by id (Freeform, web pages), not files.
    readonly property bool isItemLibrary: root.freeform || root.web
    /// The library listed: its browser, folders and items.
    readonly property FolderLibrary library: !root.session ? null
                                 : root.isWeb ? root.session.webLibrary
                                 : root.isFreeform ? root.session.freeformLibrary
                                 : root.session.media.library(root.kind)

    /// The words and glyph the kind shows, and what it adds to a service
    /// (ContentTypes' ``browser``).
    readonly property var kindText: ContentTypes.of(root.isFreeform ? "freeform" : root.isWeb ? "web"
                                                    : root.isImage ? "image" : root.isVideo ? "video"
                                                    : "audio").browser

    readonly property var browserModel: root.library ? root.library.browser : null
    readonly property var currentFolderId: root.library ? root.library.folderId : -1
    readonly property bool atRoot: root.currentFolderId < 0
    readonly property bool iconsMode: root.session && root.session.media.mediaViewMode === "icons"

    function clearSelection() {
        root.selectedParent = false
        root.entrySelection.clear()
    }

    function browserEntry(row) {
        const model = root.browserModel
        if (!model || row < 0 || row >= model.rowCount())
            return null
        const ix = model.index(row, 0)
        return {
            kind: String(model.data(ix, MediaBrowserModel.KindRole) || ""),
            entryId: Number(model.data(ix, MediaBrowserModel.IdRole)),
            filename: String(model.data(ix, MediaBrowserModel.FilenameRole) || "")
        }
    }

    /// Whether the entry ``kind`` ``entryId`` ``filename`` is selected, as
    /// entryKey() names it.
    function isSelected(kind, entryId, filename) {
        return root.entrySelection.contains(root.entryKey(kind, entryId, filename))
    }

    function selectParent() {
        root.entrySelection.clear()
        root.selectedParent = true
        root.selectionChanged()
    }

    function selectFile(fn, multi) {
        root.pick(root.entryKey("file", -1, fn), multi)
    }

    function selectItem(id, multi) {
        root.pick(root.entryKey("file", id, ""), multi)
    }

    function selectFolder(id, multi) {
        root.pick(root.entryKey("folder", id, ""), multi)
    }

    /// The selection key of an entry, or null for one that cannot be selected
    /// (the parent row, a missing id or filename).
    function entryKey(kind, entryId, filename) {
        if (kind === "folder")
            return (entryId !== undefined && entryId >= 0) ? "folder:" + Number(entryId) : null
        if (kind !== "file")
            return null
        if (root.isItemLibrary)
            return (entryId !== undefined && entryId >= 0) ? "item:" + Number(entryId) : null
        return (filename && filename.length) ? "file:" + filename : null
    }

    /// The selected keys of ``kind`` ("folder", "file", "item"), without the prefix.
    function keysOfKind(kind) {
        const prefix = kind + ":"
        const out = []
        const keys = root.entrySelection.keys
        for (let i = 0; i < keys.length; ++i) {
            if (keys[i].startsWith(prefix))
                out.push(keys[i].slice(prefix.length))
        }
        return out
    }

    function pick(key, multi) {
        if (key === null)
            return
        if (multi)
            root.entrySelection.toggle(key)
        else
            root.entrySelection.selectOnly(key)
    }

    /// The search starts empty each time the tab shows.
    function leave() {
        root.search = ""
    }

    /// The selected keys of ``kind`` (see keysOfKind), in the order the
    /// browser shows them.
    function keysInListOrder(kind) {
        const rowOf = key => root.entrySelection.rowOfKey(kind + ":" + key)
        return root.keysOfKind(kind).sort((a, b) => rowOf(a) - rowOf(b))
    }

    function enterFolder(id) {
        if (!root.library || id < 0)
            return
        root.library.setFolder(id)
        root.clearSelection()
    }

    /// A media tab's own key, up a folder (ListKeys.isUp), before the
    /// library's.
    function listKeyPressed(event) {
        if (ListKeys.isUp(event)) {
            root.goUp()
            return true
        }
        return root.listKeys(event)
    }

    /// Return: what a double-click does (activateEntry) on the parent row, a
    /// folder or a file (``live``: Shift held).
    function activateSelected(live) {
        if (root.selectedParent)
            root.goUp()
        else if (root.selectedFolderId >= 0)
            root.activateEntry("folder", root.selectedFolderId, "", live)
        else if (root.isItemLibrary && root.selectedItemId >= 0)
            root.activateEntry("file", root.selectedItemId, "", live)
        else if (root.selectedFilename.length)
            root.activateEntry("file", -1, root.selectedFilename, live)
    }

    function goUp() {
        if (!root.library || root.atRoot)
            return
        root.library.folderUp()
        root.clearSelection()
    }

    /// Open a folder, or send a file to its stack (cued where the stack has
    /// a Preview). With Shift: a file goes straight live, and an image folder
    /// is sent as a whole rather than opened.
    function activateEntry(kind, entryId, filename, shiftHeld) {
        if (kind === "parent") {
            root.goUp()
            return
        }
        if (kind === "folder") {
            if (shiftHeld && root.isImage && root.session) {
                root.show.live.playImageFolder(entryId, 0)
                return
            }
            root.enterFolder(entryId)
            return
        }
        if (kind === "file") {
            const live = !!shiftHeld
            if (root.isFreeform && entryId >= 0)
                root.show.live.playFreeform(entryId, live)
            else if (root.isWeb && entryId >= 0)
                root.show.live.playWebPage(entryId, live)
            else if (filename && filename.length) {
                if (root.isImage)
                    root.show.live.playImage(filename, live)
                else if (root.isVideo)
                    root.show.live.playVideo(filename, false, live)
                else if (root.isAudio)
                    root.show.live.playAudio(filename, false, live)
            }
        }
    }

    function toggleView() {
        if (!root.session)
            return
        root.session.media.mediaViewMode = root.iconsMode ? "list" : "icons"
    }

    /// The name the browser shows for item ``id`` of the item library.
    function folderName(id) {
        const row = root.entrySelection.rowOfKey(root.entryKey("folder", id, ""))
        const name = row >= 0 ? MultiSelect.modelValue(root.browserModel, row, MediaBrowserModel.NameRole)
                              : ""
        return String(name || "")
    }

    function itemName(id) {
        const row = root.entrySelection.rowOfKey(root.entryKey("file", id, ""))
        const name = row >= 0 ? MultiSelect.modelValue(root.browserModel, row, MediaBrowserModel.NameRole)
                              : ""
        return String(name || "")
    }

    /// What sync knows of ``filename`` while it is not here
    /// (``MediaController::arrival``); empty for what is, and for the item
    /// libraries.
    function arrivalOf(filename) {
        if (!root.session || root.isItemLibrary || !filename || !filename.length)
            return ({})
        return root.session.media.arrival(root.kind, filename, root.session.media.arrivalsRevision)
    }

    /// The ids of the files named ``list`` that the browser shows, in its
    /// order.
    function fileIdsForFilenames(list) {
        const fileIds = []
        if (!root.browserModel || !list || !list.length)
            return fileIds
        const rows = []
        for (let i = 0; i < list.length; ++i) {
            const row = root.entrySelection.rowOfKey(root.entryKey("file", -1, String(list[i])))
            if (row >= 0 && rows.indexOf(row) < 0)
                rows.push(row)
        }
        rows.sort((a, b) => a - b)
        for (let i = 0; i < rows.length; ++i) {
            const e = root.browserEntry(rows[i])
            if (e && e.kind === "file" && e.entryId >= 0)
                fileIds.push(e.entryId)
        }
        return fileIds
    }

    /// What the selection adds to a service, in the browser's order.
    function orderedServiceItems() {
        const items = []
        if (!root.browserModel)
            return items
        const keys = root.entrySelection.keys
        const rows = []
        for (let i = 0; i < keys.length; ++i) {
            const row = root.entrySelection.rowOfKey(keys[i])
            if (row >= 0)
                rows.push(row)
        }
        rows.sort((a, b) => a - b)
        for (let i = 0; i < rows.length; ++i) {
            const e = root.browserEntry(rows[i])
            if (!e || e.kind === "parent")
                continue
            if (e.kind === "folder" && root.isSelected("folder", e.entryId, "")) {
                items.push({ kind: root.kindText.serviceFolder, folderIds: [e.entryId] })
            } else if (e.kind === "file") {
                if (root.isFreeform && root.isSelected("file", e.entryId, ""))
                    items.push({ kind: "freeform", freeformId: e.entryId })
                else if (root.isWeb && root.isSelected("file", e.entryId, ""))
                    items.push({ kind: "web", pageIds: [e.entryId] })
                else if (!root.isItemLibrary && root.isSelected("file", -1, e.filename))
                    items.push({ kind: root.kindText.serviceItem, filenames: [e.filename] })
            }
        }
        return items
    }

    function addToService() {
        if (!root.canAdd)
            return
        const payload = root.serviceAddPayload()
        if (payload && !root.applyLibraryPayload(payload) && root.session && payload.kind === "batch") {
            const items = payload.items || []
            for (let i = 0; i < items.length; ++i)
                root.applyLibraryPayload(items[i])
        }
    }

    function serviceAddPayload() {
        const items = root.orderedServiceItems()
        if (items.length === 1)
            return items[0]
        if (items.length > 1)
            return { kind: "batch", items: items }
        return null
    }

    function serviceAddLabel(payload) {
        const n = root.selectionCount
        if (n > 1)
            return qsTr("%n item(s)", "", n)
        if (payload && payload.filenames && payload.filenames.length)
            return payload.filenames[0]
        if (payload && payload.kind === "freeform")
            return qsTr("Freeform")
        if (payload && payload.folderIds)
            return qsTr("Folder")
        // The panel words it for its rundown: a service or a schedule.
        return ""
    }
}
