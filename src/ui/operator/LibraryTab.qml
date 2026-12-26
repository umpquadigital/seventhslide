pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs
import SeventhSlide
import "../js/ListKeys.js" as ListKeys

// One tab of the library panel: Songs, Freeform, Bibles, Videos, Images, Audio,
// and behind the strip's arrow Browser and Live.
// LibraryPanel runs its toolbar, search field and add key through this
// interface and never asks which tab is showing; each tab sets what it offers
// and overrides the actions it has. A press on a row or in the tab's empty
// space gives the tab the keys, which it answers as every list of the
// library does (ListKeys) while it shows; the add key goes on to the window
// (Main.qml), which adds from the rundown too.
FocusScope {
    id: tab

    /// The panel it is a tab of. Untyped, as LibraryPanel makes the tabs and
    /// Qt refuses the cycle.
    required property var panel // LibraryPanel
    readonly property SessionFacade session: tab.panel.session
    /// The show its items play on and are added to the rundown of.
    readonly property ShowConsole show: tab.panel.show
    /// The Service panel, for library -> service drag-to-add.
    readonly property ServicePanel serviceHost: tab.panel.serviceHost
    /// The tab showing.
    readonly property bool current: tab.panel.activeTab === tab
    /// What is selected in the tab: its rows' presses select in it, and a
    /// press in the tab's empty space draws a marquee over it.
    required property ListSelection marqueeSelection
    // A press on a row may become a drag (LibraryRowPress).
    property bool libDragging: false
    property real pressX: 0
    property real pressY: 0
    property real pressMs: 0
    /// A row's drag starts at twice the distance a reorder's does (and twice
    /// that again just after the press, MultiSelect.shouldStartDrag), so a
    /// click never arms a service ghost.
    readonly property real dragThreshold: Style.dragStart * 2

    /// Its name where it is remembered (the tab showing, per computer).
    required property string tabId
    /// The tab strip's label: the name of the kind it holds.
    readonly property string title: ContentTypes.ofTab(tab.tabId)?.label ?? ""
    property string searchPlaceholder
    /// What the search field holds on this tab.
    property string search: ""

    // The toolbar buttons this tab shows.
    property bool offersCreate: false
    /// Ways to create, as ``[{id, label, icon}]``; ``createChosen(id)`` runs
    /// the one picked. The create button runs the only one at once, and
    /// opens a menu of them otherwise.
    property var createChoices: []
    /// The create menu ends with New folder, which runs ``newFolder``.
    property bool offersNewFolder: false
    /// Ways to export what is selected, as ``[{id, label, icon}]``;
    /// ``exportChosen(id)`` runs the one picked. With any, the toolbar shows
    /// an export button, which runs the only one at once and opens a menu of
    /// them otherwise.
    property var exportChoices: []
    readonly property bool offersExport: tab.exportChoices.length > 0
    property bool offersEdit: false
    property bool offersConvert: false
    /// Ways to convert what is selected, as ``[{id, label, icon}]``;
    /// ``convertChosen(id)`` runs the one picked. The convert button runs the
    /// only one at once, and opens a menu of them otherwise.
    property var convertChoices: [{ id: "freeform", label: qsTr("Save as Freeform…"), icon: "freeform" }]
    property bool offersDuplicate: false
    property bool offersDelete: false
    property bool offersViewToggle: false
    /// Controls of the tab's own at the start of the toolbar, in its free
    /// space, with the buttons after them (the Bibles tab's translation
    /// picker), or null.
    property Component toolbarExtra: null

    /// How many selected things Add would put in the service.
    property int addableSelectionCount: 0
    property bool canEdit: false
    property bool canConvert: false
    /// What the convert button does on this tab, in words (its tip).
    property string convertHint: qsTr("Save as Freeform")
    property bool canDuplicate: false
    property bool canDelete: false
    /// Something is selected that can be exported.
    property bool canExport: false
    readonly property bool serviceOpen: tab.show.rundown.open
    /// A row dragged out has somewhere to go: the open service, or a stack's
    /// tab in the Controller.
    readonly property bool canDragOut: tab.serviceOpen
                                       || (!!tab.serviceHost && tab.serviceHost.stackTabsShown)
    readonly property bool canAdd: tab.serviceOpen && tab.addableSelectionCount > 0

    /// Delete was pressed with something deletable selected: the panel asks
    /// first, as its Delete button does.
    signal deleteAsked()

    anchors.fill: parent
    anchors.margins: Style.wellPad
    visible: tab.current

    /// The tab was switched to, or away from.
    function enter() {}
    function leave() {}
    function clearSelection() {
        tab.marqueeSelection.clear()
        tab.marqueeSelection.endMarquee()
    }
    /// Close the tab's own menus.
    function closeMenus() {}

    // Toolbar actions; each runs only where its button shows.
    function createChosen(id) {}
    function newFolder() {}
    function exportChosen(id) {}
    function editSelected() {}
    function convertChosen(id) {}
    function duplicateSelected() {}
    function toggleView() {}
    /// What the delete confirm asks.
    function deleteText() {
        return qsTr("Delete the selected item?")
    }
    /// Delete what is selected. Stops at the first refusal and returns it;
    /// "" when everything went.
    function deleteSelected() {
        return ""
    }
    /// Add what is selected to the open service.
    function addToService() {}
    /// Return on the selection: what a double-click on its current row does,
    /// leaving the rest selected; ``live`` with Shift held.
    function activateSelected(live) {}

    /// A key pressed while the tab has the keys; true when it was used. A tab
    /// with keys of its own (a media tab's up a folder) answers them first
    /// and hands the rest to ``listKeys``.
    function listKeyPressed(event) {
        return tab.listKeys(event)
    }
    /// The library's list keys (ListKeys) but the add key: a key that is one
    /// of them is used even when there is nothing for it to do.
    function listKeys(event) {
        if (ListKeys.isActivate(event)) {
            tab.activateSelected(!!(event.modifiers & Qt.ShiftModifier))
            return true
        }
        if (ListKeys.isDelete(event)) {
            if (tab.canDelete)
                tab.deleteAsked()
            return true
        }
        if (ListKeys.isEdit(event)) {
            if (tab.canEdit)
                tab.editSelected()
            return true
        }
        return false
    }
    // A hidden tab, or one in a folded panel, keeps the keys it had but
    // answers none of the list keys.
    Keys.onPressed: function (event) {
        if (tab.visible && tab.listKeyPressed(event))
            event.accepted = true
    }
    /// A marquee begins in the tab's empty space (ListMarqueeArea): a press
    /// there ends a search edit and any drag out.
    function marqueeStarting() {
        tab.panel.clearFieldFocus()
        tab.libDragging = false
        tab.cancelLibAdd()
    }

    // The search field's keys. Each returns whether the tab used the key.
    function searchKeyPressed(key) {
        return false
    }
    function searchSubmitted() {
        return false
    }
    function searchEscaped() {
        return false
    }

    // Exports, which the tabs start through these and session.exporter.

    /// Ask which output's slides and where the ZIP file goes, showing what
    /// is exported (``subject``, and what it is as ``detail``) under this
    /// tab's glyph and naming the file for ``fileTitle``; then
    /// ``start(outputId, file)`` starts the export and returns its request id.
    function exportImages(subject, detail, fileTitle, start) {
        tab._exportStart = start
        const ask = imageExportLoader.load() as ExportImagesDialog
        ask.openFor(subject, detail, ContentTypes.ofTab(tab.tabId)?.icon ?? "image", fileTitle)
    }

    /// Ask for a folder (titling the chooser ``title``); then
    /// ``start(folder)`` starts the export into it and returns its request id.
    function exportToFolder(title, start) {
        tab._exportStart = start
        const chooser = folderExportLoader.load() as FolderDialog
        chooser.title = title
        chooser.currentFolder = tab.session.exporter.lastFolder
        chooser.open()
    }

    /// The exports this tab started, by request id, whose outcome it reports.
    property var _exportRequests: []
    /// What starts the export being asked about (see exportImages).
    property var _exportStart: null

    /// Run ``_exportStart`` with ``args`` and follow the export it starts.
    function _start(...args) {
        const start = tab._exportStart
        tab._exportStart = null
        const requestId = start ? start(...args) : -1
        if (requestId !== undefined && requestId >= 0)
            tab._exportRequests = tab._exportRequests.concat([requestId])
    }

    // Empty space draws a marquee over the rows of ``marqueeSelection``,
    // above what the tab shows. It may start in the panel's padding round the
    // tab.
    ListMarqueeArea {
        selection: tab.marqueeSelection
        bleed: Style.wellPad
        onStarting: {
            tab.forceActiveFocus()
            tab.marqueeStarting()
        }
    }

    Connections {
        target: tab.session.exporter
        function onExportFinished(requestId, result) {
            if (tab._exportRequests.indexOf(requestId) < 0)
                return
            tab._exportRequests = tab._exportRequests.filter(id => id !== requestId)
            if (!result.ok)
                exportError.ask(result.errors.join("\n"))
            else if (result.notes && result.notes.length > 0)
                tab.tellDone(qsTr("Exported"), result.notes.join("\n"))
        }
    }

    // What an export asks, made the first time a tab exports.
    LazyLoader {
        id: imageExportLoader
        objectName: "ExportImagesDialog"
        sourceComponent: ExportImagesDialog {
            session: tab.session
            onChosen: function (outputId, file) {
                tab._start(outputId, file)
            }
        }
    }

    LazyLoader {
        id: folderExportLoader
        objectName: "FolderDialog"
        sourceComponent: FolderDialog {
            id: folderExport
            onAccepted: tab._start(folderExport.selectedFolder.toString())
        }
    }

    AppDialog {
        id: exportError
        title: qsTr("Could not export")
        acknowledge: true
    }

    AppDialog {
        id: exportNotes
        objectName: "libraryNotes"
        title: qsTr("Exported")
        acknowledge: true
    }

    /// Say why an export could not start (``text``).
    function tellExportError(text) {
        exportError.ask(text)
    }

    /// Say how something finished well, under ``title`` (an import's count
    /// and what it left out).
    function tellDone(title, text) {
        exportNotes.title = title
        exportNotes.ask(text)
    }

    /// Ask where a file of ``filter`` (a name filter) ending in ``suffix``
    /// goes, starting at ``suggested``; then ``start(file)`` starts the
    /// export and returns its request id.
    function exportToFile(title, filter, suffix, suggested, start) {
        tab._exportStart = start
        const chooser = fileExportLoader.load() as FileDialog
        chooser.title = title
        chooser.nameFilters = [filter]
        chooser.defaultSuffix = suffix
        chooser.selectedFile = suggested
        chooser.open()
    }

    LazyLoader {
        id: fileExportLoader
        objectName: "FileExportDialog"
        sourceComponent: FileDialog {
            id: fileExport
            fileMode: FileDialog.SaveFile
            onAccepted: tab._start(fileExport.selectedFile.toString())
        }
    }

    // Library -> service (or a stack's tab) drags, through the service column.

    /// Add ``payload`` at the end of the open service. False without a host.
    function applyLibraryPayload(payload) {
        if (!payload || !tab.serviceHost)
            return false
        return tab.serviceHost.applyLibAddPayload(payload, -1)
    }

    function beginLibAdd(payload, label, mapItem, mx, my) {
        if (!tab.serviceHost || !tab.serviceHost.libAddDroppable(payload))
            return false
        const gx = mapItem ? mx : 16
        const gy = mapItem ? my : 16
        return tab.serviceHost.beginLibAddDrag(payload, label, gx, gy)
    }

    function updateLibAdd(mapItem, mx, my) {
        if (!tab.serviceHost || !tab.serviceHost.libAddDragActive)
            return
        tab.serviceHost.updateLibAddDragFrom(mapItem, mx, my)
    }

    /// ``live``: Shift was held at the drop (a stack's tab takes it live).
    function finishLibAdd(mapItem, mx, my, live) {
        if (!tab.serviceHost || !tab.serviceHost.libAddDragActive)
            return false
        return tab.serviceHost.finishLibAddDragFrom(mapItem, mx, my, live)
    }

    function cancelLibAdd() {
        if (tab.serviceHost)
            tab.serviceHost.cancelLibAddDrag()
    }

    // A row's press (LibraryRowPress), whose drag goes to the service or a
    // stack's tab here; a tab that moves rows itself replaces these. ``item``
    // is the row's press, at whose (``mx``, ``my``) the pointer is.

    /// The row's drag moved.
    function rowDragMoved(item, mx, my) {
        tab.updateLibAdd(item, mx, my)
    }
    /// The press ended: a drop while ``libDragging``. ``live``: Shift held.
    function rowReleased(item, mx, my, live) {
        if (tab.libDragging)
            tab.finishLibAdd(item, mx, my, live)
    }
    /// The press was taken away, or became a double-click.
    function rowCanceled() {
        if (tab.libDragging)
            tab.cancelLibAdd()
    }
}
