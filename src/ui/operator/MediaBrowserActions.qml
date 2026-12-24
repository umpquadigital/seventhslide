pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs
import SeventhSlide

// A media tab's toolbar (MediaBrowser, built on this): what it offers and
// what each action does - create, import, download, convert, export, edit,
// rename, duplicate and delete - with the dialogs they ask through, each made
// the first time it is asked for.
MediaBrowserEntries {
    id: root
    offersCreate: true
    // A Freeform item or a web page is made here; video and sound can come
    // from the internet too, images from this computer, and a PowerPoint
    // presentation's slides as an image folder where PowerPoint is installed.
    createChoices: root.isFreeform ? [{ id: "new", label: qsTr("New Freeform item"), icon: "freeform" },
                                      { id: "importFile", label: qsTr("Import Freeform file…"), icon: "import" }]
                 : root.isWeb ? [{ id: "new", label: qsTr("New web page…"), icon: "web" }]
                 : root.isVideo || root.isAudio
                   ? [{ id: "computer", label: qsTr("From this computer…"), icon: "import" },
                      { id: "internet", label: qsTr("From the internet…"), icon: "globe" }]
                 : root.session && root.session.powerPoint.available
                   ? [{ id: "computer", label: qsTr("From this computer…"), icon: "import" },
                      { id: "powerPoint", label: qsTr("From a PowerPoint presentation…"), icon: "folder" }]
                 : [{ id: "computer", label: qsTr("From this computer…"), icon: "import" }]
    offersNewFolder: true
    // Freeform items leave as their slides; media files leave as the files
    // they are. Web pages are addresses, kept only here.
    exportChoices: root.isFreeform ? [{ id: "images", label: qsTr("As images…"), icon: "image" },
                                      { id: "file", label: qsTr("As a transferable bundle…"), icon: "freeform" }]
                 : root.isWeb ? []
                 : [{ id: "files", label: qsTr("To a folder…"), icon: "folder" }]
    canExport: root.selectedEntryCount > 0
    offersEdit: true
    offersDuplicate: root.isItemLibrary
    offersDelete: true
    offersConvert: !root.isItemLibrary
    offersViewToggle: true
    addableSelectionCount: root.selectedEntryCount
    canEdit: root.selectedEntryCount === 1
    canDuplicate: root.isItemLibrary && root.selectedItemIds.length > 0
    canDelete: root.selectedEntryCount > 0
    // Files convert; images, and folders of them, also save as Freeform.
    canConvert: root.canConvertFiles || (root.isImage && root.selectedEntryCount > 0)
    convertChoices: {
        const files = { id: "files", label: qsTr("Convert…"), icon: "image" }
        const freeform = { id: "freeform", label: qsTr("Save as Freeform…"), icon: "freeform" }
        if (!root.isImage)
            return [files]
        return root.canConvertFiles ? [files, freeform] : [freeform]
    }
    convertHint: root.canConvert && !root.canConvertFiles ? qsTr("Save as Freeform") : qsTr("Convert")

    /// Save image files ``files`` and the images in ``folders`` as a Freeform
    /// item, ``name`` suggested.
    signal saveAsFreeformRequested(var files, var folders, string name)

    /// Files only: a folder is not one thing to convert.
    readonly property bool canConvertFiles: !root.isItemLibrary && root.selectedFilenames.length > 0
                                            && root.selectedFolderIds.length === 0

    property string folderNameMode: "create"  // create | rename | renameFile
    property string renameLockedExt: ""

    // ---- Library actions: the library toolbar, on this tab ----

    /// Freeform: a new, untitled item, open in the editor. A web page: its
    /// dialog, empty. Media: import files.
    function createItem() {
        if (!root.session)
            return
        if (root.isWeb) {
            root.webPageDialog().openNew()
            return
        }
        if (!root.isFreeform) {
            root.importDialog().open()
            return
        }
        const id = root.session.freeformLibrary.createFreeform(qsTr("Untitled"))
        if (id >= 0)
            root.session.slideEdit.openFreeform(id)
    }

    /// Copy media files ``paths`` (urls) into the folder showing, in the background.
    function importFiles(paths, folderId) {
        if (!root.session || root.isItemLibrary)
            return
        root.session.media.importMedia(root.kind, paths, folderId)
    }

    /// The probe the Convert dialog waits for, and the conversions it asked
    /// for whose errors this tab reports.
    property var convertProbeId: -1
    property var convertRequests: []

    function convertChosen(id) {
        if (!root.canConvert)
            return
        if (id === "freeform")
            root.saveSelectedAsFreeform()
        else if (id === "files")
            root.convertFiles()
    }

    /// Ask to save the selected images and folders as one Freeform item, named
    /// for the one selected.
    function saveSelectedAsFreeform() {
        const files = root.keysInListOrder("file")
        const folders = root.keysInListOrder("folder").map(Number)
        let name = ""
        if (files.length + folders.length === 1)
            name = folders.length ? root.entryName("folder", folders[0])
                                  : root.splitNameExt(root.displayNameForFile(files[0])).stem
        root.saveAsFreeformRequested(files, folders,
                                     name.length ? name + qsTr(" (edit)") : qsTr("Untitled"))
    }

    /// Open Convert on the selected files, reading the first for its choices.
    function convertFiles() {
        const media = root.session.media
        const files = root.selectedFilenames.map(fn => ({
            title: media.mediaFileDisplayName(root.kind, fn),
            filename: fn,
            // Its library thumbnail, until a video's probe brings a frame.
            thumb: media.mediaThumbUrl(root.kind, fn)
        }))
        root.convertDialog().openFor(root.isVideo ? "video" : root.isAudio ? "audio" : "image", files)
        root.convertProbeId = root.session.convert.probeMedia(root.kind, files[0].filename)
    }

    Connections {
        target: root.session ? root.session.convert : null
        function onProbeFinished(requestId, result) {
            if (requestId !== root.convertProbeId)
                return
            root.convertProbeId = -1
            root.convertDialog().setProbe(result, result.ok ? "" : result.error)
        }
        function onConvertFinished(requestId, result) {
            const at = root.convertRequests.indexOf(requestId)
            if (at < 0)
                return
            root.convertRequests = root.convertRequests.filter(id => id !== requestId)
            if (!result.ok)
                root.reportActionError(qsTr("Convert"), result.errors.join("\n"))
        }
    }

    function createChosen(id) {
        if (!root.session)
            return
        if (id === "new")
            root.createItem()
        else if (id === "importFile")
            root.freeformImportDialog().start()
        else if (id === "computer")
            root.importDialog().open()
        else if (id === "internet")
            root.downloadDialog().openDialog(root.isAudio)
        else if (id === "powerPoint")
            root.powerPointDialog().open()
    }

    /// The PowerPoint imports this tab started, whose ends it reports.
    property var powerPointRequests: []

    Connections {
        target: root.session ? root.session.powerPoint : null
        function onImportFinished(requestId, result) {
            if (root.powerPointRequests.indexOf(requestId) < 0)
                return
            root.powerPointRequests = root.powerPointRequests.filter(id => id !== requestId)
            if (!root.reportActionError(qsTr("Could not import the presentation"), result.error)
                    && root.currentFolderId === result.parentId)
                root.selectFolder(result.folderId, false)
        }
    }

    /// Freeform: the selected items and folders as images, or as a Freeform
    /// file. Media: the selected files, and folders with all in them, copied
    /// out to a folder.
    function exportChosen(id) {
        if (!root.canExport || !root.session)
            return
        const exporter = root.session.exporter
        const folders = root.keysInListOrder("folder").map(Number)
        if (root.isFreeform) {
            const items = root.keysInListOrder("item").map(Number)
            const single = items.length === 1 && !folders.length
            const oneFolder = !items.length && folders.length === 1
            const name = (single && root.entryName("file", items[0]))
                         || (oneFolder && root.entryName("folder", folders[0])) || qsTr("Freeform")
            if (id === "images") {
                const subject = single || oneFolder ? name
                                : !folders.length ? qsTr("%n item(s)", "", items.length)
                                : !items.length ? qsTr("%n folder(s)", "", folders.length)
                                : qsTr("%1 and %2").arg(qsTr("%n item(s)", "", items.length))
                                                   .arg(qsTr("%n folder(s)", "", folders.length))
                root.exportImages(subject, qsTr("Freeform"), name, (outputId, file) =>
                                  exporter.exportFreeformImages(items, folders, outputId, file))
            } else if (id === "file") {
                const suffix = exporter.freeformFileExtension(items.length, folders.length > 0)
                const filter = qsTr("Freeform files (*%1)").arg(suffix)
                root.exportToFile(qsTr("Export as a Freeform file"), filter, suffix.slice(1),
                                  exporter.suggestedFileWith(name, suffix),
                                  file => exporter.exportFreeformFile(items, folders, file))
            }
        } else if (id === "files" && !root.isItemLibrary) {
            const files = root.keysInListOrder("file")
            root.exportToFolder(qsTr("Export to a folder"), folder =>
                                exporter.exportMediaFiles(root.kind, files, folders, folder))
        }
    }

    /// The downloads this tab started, whose errors it reports.
    property var downloadRequests: []

    Connections {
        target: root.session ? root.session.download : null
        function onDownloadFinished(requestId, result) {
            if (root.downloadRequests.indexOf(requestId) < 0)
                return
            root.downloadRequests = root.downloadRequests.filter(id => id !== requestId)
            if (!result.ok)
                root.reportActionError(qsTr("Download"), result.errors.join("\n"))
        }
    }

    /// Open the selected Freeform item in its editor, or a web page in its
    /// dialog; rename anything else.
    function editSelected() {
        if (!root.canEdit)
            return
        if (root.isItemLibrary && root.selectedFolderId < 0 && root.selectedItemId >= 0)
            root.editItem(root.selectedItemId)
        else
            root.promptRename()
    }

    function editItem(id) {
        if (root.isFreeform)
            root.session.slideEdit.openFreeform(id)
        else if (root.isWeb)
            root.webPageDialog().openFor(root.session.webLibrary.page(id))
    }

    /// Duplicate the selected items of the item library (Freeform, web
    /// pages). Duplicating a row is each library's own, as it keys its rows.
    function duplicateSelected() {
        if (!root.canDuplicate || !root.session)
            return
        const ids = root.selectedItemIds
        for (let i = 0; i < ids.length; ++i) {
            if (root.isWeb)
                root.session.webLibrary.duplicateItem(ids[i])
            else
                root.session.freeformLibrary.duplicateItem(ids[i])
        }
    }

    /// What the delete confirm asks, and what it does to files still on their
    /// way here.
    function deleteText() {
        const n = root.selectionCount
        let text
        if (n > 1)
            text = root.selectedFolderIds.length
                   ? qsTr("Delete the %n selected items? Folders and their contents will be removed.", "", n)
                   : qsTr("Permanently delete the %n selected items from the library?", "", n)
        else if (root.selectedFolderIds.length)
            text = root.kindText.deleteFolder
        else
            text = root.kindText.deleteOne
        if (root.isItemLibrary || !root.session)
            return text
        const note = root.session.media.arrivingDeleteNote(root.kind, root.selectedFilenames, root.selectedFolderIds)
        return note.length ? text + " " + note : text
    }

    /// Delete what is selected, all of it or none: "" when it went, else the
    /// refusal, with nothing deleted.
    function deleteSelected() {
        if (!root.canDelete || !root.session || !root.library)
            return ""
        const doomed = root.isItemLibrary ? root.selectedItemIds : root.selectedFilenames
        const err = root.library.deleteItems(doomed, root.selectedFolderIds)
        if (err.length)
            return err
        root.clearSelection()
        return ""
    }

    function newFolder() {
        folderNameMode = "create"
        root.renameLockedExt = ""
        folderNameDialog.ask(qsTr("New folder"))
    }

    function promptRenameFolder() {
        if (root.selectedFolderId < 0 || !root.session)
            return
        root.renameLockedExt = ""
        folderNameMode = "rename"
        folderNameDialog.ask(root.entryName("folder", root.selectedFolderId) || qsTr("Folder"))
    }

    function displayNameForFile(filename) {
        if (!filename || !filename.length)
            return ""
        if (root.session)
            return root.session.media.mediaFileDisplayName(root.kind, filename) || filename
        return filename
    }

    function splitNameExt(name) {
        const s = String(name || "")
        const dot = s.lastIndexOf(".")
        if (dot <= 0)
            return { stem: s, ext: "" }
        return { stem: s.substring(0, dot), ext: s.substring(dot) }
    }

    function promptRenameFile() {
        if (!root.selectedFilename.length || !root.session)
            return
        const display = root.displayNameForFile(root.selectedFilename)
        const parts = root.splitNameExt(display)
        // Prefer on-disk extension when display has none (rare).
        const diskParts = root.splitNameExt(root.selectedFilename)
        root.renameLockedExt = parts.ext.length ? parts.ext : diskParts.ext
        if (root.isAudio) {
            // An audio file's name, and the fades it sets for itself.
            root.audioFileDialog().openFor(root.selectedFilename, parts.stem, root.renameLockedExt,
                                           root.session.media.audioFileFades(root.selectedFilename))
            return
        }
        folderNameMode = "renameFile"
        folderNameDialog.ask(parts.stem)
    }

    /// Keep what the audio file dialog says of ``filename``: its title, if it
    /// changed, and its fades.
    function saveAudioFile(filename, stem, fades) {
        const parts = root.splitNameExt(root.displayNameForFile(filename))
        if (stem !== parts.stem) {
            const result = root.session.media.renameMediaFile(root.kind, filename, stem)
            if (root.reportActionError(qsTr("Could not rename"), result ? result.error : ""))
                return
        }
        root.reportActionError(qsTr("Could not save the fades"),
                               root.session.media.setAudioFileFades(filename, fades))
    }

    function promptRename() {
        if (root.selectedFolderId >= 0)
            root.promptRenameFolder()
        else if (root.isItemLibrary)
            return
        else if (root.selectedFilename.length)
            root.promptRenameFile()
    }

    /// Show ``err`` (an entry point's returned message) under ``title``; true
    /// when there was one. The prompt that asked has already closed.
    function reportActionError(title, err) {
        if (!err || !err.length)
            return false
        actionError.title = title
        actionError.ask(err)
        return true
    }

    function submitFolderName() {
        if (!root.session)
            return
        const name = folderNameDialog.trimmedValue
        if (!name.length)
            return
        if (folderNameMode === "rename") {
            const err = root.library.renameFolder(root.selectedFolderId, name)
            root.reportActionError(qsTr("Could not rename folder"), err)
            return
        }
        if (folderNameMode === "renameFile") {
            const result = root.session.media.renameMediaFile(root.kind, root.selectedFilename, name)
            if (root.reportActionError(qsTr("Could not rename"), result ? result.error : ""))
                return
            const next = (result && result.filename) ? result.filename : root.selectedFilename
            if (next && next.length)
                root.selectFile(next, false)
            return
        }
        const id = root.library.createFolder(name)
        if (id >= 0)
            root.selectFolder(id, false)
    }

    AppPromptDialog {
        id: folderNameDialog
        title: {
            if (root.folderNameMode === "renameFile")
                return root.kindText.renameTitle
            if (root.folderNameMode === "rename")
                return qsTr("Rename folder")
            return qsTr("New folder")
        }
        acceptLabel: root.folderNameMode === "create" ? qsTr("Create") : qsTr("Rename")
        suffix: root.folderNameMode === "renameFile" ? root.renameLockedExt : ""
        onAccepted: root.submitFolderName()
    }

    AppDialog {
        id: actionError
        acknowledge: true
    }

    // The kind's dialogs, each made the first time it is asked for.
    function downloadDialog(): DownloadDialog {
        return downloadLoader.load() as DownloadDialog
    }
    function webPageDialog(): WebPageDialog {
        return webPageLoader.load() as WebPageDialog
    }
    function convertDialog(): ConvertDialog {
        return convertLoader.load() as ConvertDialog
    }
    function importDialog(): FileDialog {
        return importLoader.load() as FileDialog
    }
    function freeformImportDialog(): FreeformImportDialog {
        return freeformImportLoader.load() as FreeformImportDialog
    }
    function audioFileDialog(): AudioFileDialog {
        return audioFileLoader.load() as AudioFileDialog
    }
    function powerPointDialog(): FileDialog {
        return powerPointLoader.load() as FileDialog
    }

    // Import a Freeform file or a service's package.
    LazyLoader {
        id: freeformImportLoader
        objectName: "FreeformImportDialog"
        sourceComponent: FreeformImportDialog {
            id: freeformImport
            session: root.session
            onFailed: function (why) { root.reportActionError(qsTr("Could not import"), why) }
            onImported: function (result) { root.tellDone(qsTr("Imported"), freeformImport.describe(result)) }
        }
    }

    // An audio file's Edit: its name and its own fades.
    LazyLoader {
        id: audioFileLoader
        objectName: "AudioFileDialog"
        sourceComponent: AudioFileDialog {
            id: audioFile
            onSaved: function (stem, fades) { root.saveAudioFile(audioFile.filename, stem, fades) }
        }
    }

    LazyLoader {
        id: downloadLoader
        objectName: "DownloadDialog"
        sourceComponent: DownloadDialog {
            session: root.session
            videoFolderId: root.session ? root.session.media.videoFolderId : -1
            audioFolderId: root.session ? root.session.media.audioFolderId : -1
            onStarted: function (requestId) {
                root.downloadRequests = root.downloadRequests.concat([requestId])
            }
        }
    }

    // A web page's name, address, size and zoom (the Browser tab).
    LazyLoader {
        id: webPageLoader
        objectName: "WebPageDialog"
        sourceComponent: WebPageDialog {
            session: root.session
            onSaved: function (result) {
                if (!root.reportActionError(qsTr("Could not save the page"), result.error))
                    root.selectItem(result.id, false)
            }
        }
    }

    // Convert's choices; the conversions run in session.convert, and show in
    // the bottom bar.
    LazyLoader {
        id: convertLoader
        objectName: "ConvertDialog"
        sourceComponent: ConvertDialog {
            id: convert
            missingEncoders: root.session ? root.session.convert.missingEncoders : []
            readingEncoders: root.session ? root.session.convert.readingEncoders : false
            encodersError: root.session ? root.session.convert.encodersError : ""
            onConvertRequested: function (choice, replaceOriginal, name, outKind) {
                // Sound made from a video goes to the folder Audio is showing.
                const folder = outKind === "audio" && !root.isAudio ? root.session.media.audioFolderId
                                                                     : root.currentFolderId
                const id = root.session.convert.convertMedia(root.kind,
                                                             convert.sources.map(f => f.filename),
                                                             choice, folder, replaceOriginal, name)
                root.convertRequests = root.convertRequests.concat([id])
            }
        }
    }

    // A presentation whose slides come in as an image folder, inside the
    // folder showing.
    LazyLoader {
        id: powerPointLoader
        objectName: "PowerPointFileDialog"
        sourceComponent: FileDialog {
            title: qsTr("Import a PowerPoint presentation")
            fileMode: FileDialog.OpenFile
            nameFilters: root.session ? root.session.powerPoint.nameFilters : []
            onAccepted: {
                const id = root.session.powerPoint.importSlides(selectedFile.toString(), root.currentFolderId)
                root.powerPointRequests = root.powerPointRequests.concat([id])
            }
        }
    }

    LazyLoader {
        id: importLoader
        objectName: "FileDialog"
        sourceComponent: FileDialog {
            title: root.kindText.importTitle ?? ""
            fileMode: FileDialog.OpenFiles
            nameFilters: root.isItemLibrary || !root.session
                         ? []
                         : ["%1 (%2)".arg(root.kindText.filterLabel)
                                    .arg(root.session.media.mediaFilePatterns(root.kind)),
                            qsTr("All files (*)")]
            onAccepted: root.importFiles(selectedFiles.map(function (u) { return u.toString() }),
                                         root.currentFolderId)
        }
    }
}

