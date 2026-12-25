pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// The library's Songs tab: the song list, searched by title, author,
// songbook name, number or tune, topic, key or lyric, selected with the usual list
// rules and dragged (or added) onto the service.
LibraryTab {
    id: tab

    /// Save the song ``songId`` as a new Freeform item named ``name``.
    signal saveAsFreeformRequested(int songId, string name)

    searchPlaceholder: qsTr("Search songs…")
    onSearchChanged: {
        if (tab.session)
            tab.session.library.songs.filter = tab.search
    }

    offersCreate: true
    // One button for both ways a song arrives: written here, or imported.
    createChoices: [{ id: "new", label: qsTr("New song…"), icon: "pen" },
                    { id: "computer", label: qsTr("From this computer…"), icon: "import" }]
    // Songs leave as files other programs read, as their slides, or as
    // sheets to print.
    exportChoices: [{ id: "xml", label: qsTr("As markup files…"), icon: ContentTypes.of("song").icon },
                    { id: "images", label: qsTr("As images…"), icon: "image" },
                    { id: "sheets", label: qsTr("As printable pages…"), icon: "list" }]
    offersEdit: true
    offersConvert: true
    offersDelete: true
    addableSelectionCount: tab.selectedSongIds.length
    canEdit: tab.selectedSongIds.length === 1
    canConvert: tab.selectedSongIds.length === 1
    canDelete: tab.selectedSongIds.length > 0
    canExport: tab.selectedSongIds.length > 0

    marqueeSelection: tab.songSelection

    /// The selected songs (by song id), and the one last picked.
    readonly property ListSelection songSelection: ListSelection {
        model: tab.session ? tab.session.library.songs : null
        keyRole: SongListModel.SongIdRole
        view: songList
        onChanged: tab.syncSongTitle()
    }
    readonly property var selectedSongIds: tab.songSelection.keys
    readonly property var selectedSongId: tab.songSelection.current !== null
                                          ? tab.songSelection.current : -1
    /// The current song's title; kept while a search hides its row.
    property string selectedSongTitle: ""

    function clearSelection() {
        tab.songSelection.clear()
        tab.songSelection.endMarquee()
    }

    function createChosen(id) {
        if (id === "new")
            tab.songEditor().openNewLibrary()
        else if (id === "computer")
            songDialog.open()
    }

    function editSelected() {
        if (tab.canEdit)
            tab.songEditor().openLibrary(tab.selectedSongId)
    }

    function convertChosen(id) {
        if (!tab.canConvert)
            return
        const name = tab.selectedSongTitle.length
                     ? (tab.selectedSongTitle + qsTr(" (edit)"))
                     : qsTr("Untitled")
        tab.saveAsFreeformRequested(tab.selectedSongId, name)
    }

    /// The selected songs in the order the list shows them.
    function songsInListOrder() {
        return tab.selectedSongIds.slice().sort((a, b) => tab.songSelection.rowOfKey(a)
                                                         - tab.songSelection.rowOfKey(b))
    }

    function exportChosen(id) {
        if (!tab.canExport)
            return
        const ids = tab.songsInListOrder()
        const exporter = tab.session.exporter
        if (id === "xml") {
            tab.exportToFolder(ids.length > 1 ? qsTr("Export %n songs to a folder", "", ids.length)
                                              : qsTr("Export the song to a folder"),
                               folder => exporter.exportSongXml(ids, folder))
        } else if (id === "images") {
            const several = ids.length > 1
            tab.exportImages(tab.dragLabel(), several ? "" : qsTr("Song"),
                             several ? qsTr("Songs") : tab.selectedSongTitle,
                             (outputId, file) => exporter.exportSongImages(ids, outputId, file))
        } else if (id === "sheets") {
            const choices = exporter.songSheetChoices(ids)
            if (choices.error) {
                tab.tellExportError(choices.error)
                return
            }
            const what = ids.length > 1
                         ? qsTr("The %n selected songs, as sheets to print.", "", ids.length)
                         : qsTr("\u201c%1\u201d, as a sheet to print.").arg(tab.selectedSongTitle)
            tab._exportStart = (options, target) => exporter.exportSongSheets(ids, options, target)
            const ask = sheetExportLoader.load() as ExportSongSheetsDialog
            ask.openFor(what, ids.length > 1 ? qsTr("Songs") : tab.selectedSongTitle, choices, ids.length)
        }
    }

    function deleteText() {
        const n = Math.max(1, tab.selectedSongIds.length)
        if (n > 1)
            return qsTr("Permanently delete %n songs from the library?", "", n)
        return qsTr("Permanently delete this song from the library?")
    }

    /// Delete the selected songs, all of them or none: "" when they went,
    /// else the refusal.
    function deleteSelected() {
        if (!tab.canDelete)
            return ""
        const err = tab.session.library.deleteSongs(tab.selectedSongIds.slice())
        if (err.length)
            return err
        tab.songSelection.clear()
        return ""
    }

    function addToService() {
        if (!tab.canAdd)
            return
        tab.applyLibraryPayload(tab.dragPayload())
    }

    function syncSongTitle() {
        const current = tab.songSelection.current
        if (current === null) {
            tab.selectedSongTitle = ""
            return
        }
        const row = tab.songSelection.rowOfKey(current)
        if (row >= 0)
            tab.selectedSongTitle = String(MultiSelect.modelValue(songList.model, row,
                                                                  SongListModel.TitleRole) || "")
    }

    function dragPayload() {
        return { kind: "songs", songIds: tab.selectedSongIds.slice() }
    }

    function activateSelected(live) {
        if (tab.songSelection.current !== null)
            tab.show.live.playSong(tab.songSelection.current, live)
    }

    function dragLabel() {
        if (tab.selectedSongIds.length <= 1)
            return tab.selectedSongTitle
        return qsTr("%n song(s)", "", tab.selectedSongIds.length)
    }

    LibraryList {
        id: songList
        anchors.fill: parent
        libraryTab: tab
        selection: tab.songSelection
        model: tab.session ? tab.session.library.songs : null
        // A search that finds nothing leaves the list empty, with no note.
        emptyText: tab.search.trim().length > 0 ? "" : qsTr("No songs yet")
        emptyHint: qsTr("Use + to write or import one.")

        delegate: Rectangle {
            id: songDelegate
            required property var songId
            required property string title
            required property string authors
            /// The lyric line a search found the song by, if that was all.
            required property string matchedLine
            required property int index
            readonly property string subtitle: songDelegate.matchedLine.length
                                               ? "\u201c" + songDelegate.matchedLine + "\u201d"
                                               : songDelegate.authors
            readonly property bool chosen: tab.songSelection.contains(songDelegate.songId)
            width: ListView.view.width - Style.scrollGutter(ListView.view)
            height: songDelegate.subtitle.length ? Style.listRowTallH : Style.listRowH
            color: Style.panelRowBg(songDelegate.chosen, songHover.containsMouse)
            radius: Style.radiusSmall

            Rectangle {
                id: glyphBox
                anchors.left: parent.left
                anchors.leftMargin: Style.listRowInset
                anchors.verticalCenter: parent.verticalCenter
                width: Style.listRowThumbW
                height: Style.listRowThumbH
                radius: 2
                color: Style.thumbWell
                Image {
                    anchors.centerIn: parent
                    source: Icons.url(ContentTypes.of("song").icon, Style.textCaption)
                    sourceSize: Qt.size(18, 18)
                }
            }
            Column {
                anchors.left: glyphBox.right
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Style.listRowLeadGap
                anchors.rightMargin: Style.listRowInset
                spacing: 2

                Text {
                    width: parent.width
                    text: songDelegate.title
                    textFormat: Text.PlainText
                    color: songDelegate.chosen ? Style.textStrong : Style.textBright
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    visible: songDelegate.subtitle.length > 0
                    height: visible ? implicitHeight : 0
                    text: songDelegate.subtitle
                    textFormat: Text.PlainText
                    color: songDelegate.chosen ? Style.textSoft : Style.textCaption
                    font.pixelSize: Style.fontSmall
                    font.italic: songDelegate.matchedLine.length > 0
                    elide: Text.ElideRight
                }
            }

            LibraryRowPress {
                id: songHover
                libraryTab: tab
                selection: tab.songSelection
                key: songDelegate.songId
                onDragStarted: function (x, y) {
                    tab.beginLibAdd(tab.dragPayload(), tab.dragLabel(), songHover, x, y)
                }
                onActivated: function (live) { tab.show.live.playSong(songDelegate.songId, live) }
            }
        }
    }

    /// The song editor, made the first time it is asked for.
    function songEditor(): SongEditDialog {
        return songEditLoader.load() as SongEditDialog
    }

    LazyLoader {
        id: songEditLoader
        objectName: "SongEditDialog"
        sourceComponent: SongEditDialog {
            session: tab.session
            // A song in the library is themed for the library's outputs.
            show: tab.session.libraryShow
        }
    }

    FileDialog {
        id: songDialog
        title: qsTr("Import songs")
        fileMode: FileDialog.OpenFiles
        // The file says what it is; these only narrow the list. OpenSong
        // files usually have no extension, so they show under All files.
        nameFilters: [
            qsTr("Song files (*.xml *.txt *.cho *.crd *.chopro *.chordpro *.chord *.pro *.usr *.bin)"),
            qsTr("ChordPro (*.cho *.crd *.chopro *.chordpro *.chord *.pro)"),
            qsTr("SongSelect (*.txt *.usr *.bin)"),
            qsTr("OpenLyrics, OpenSong (*.xml)"),
            qsTr("All files (*)")
        ]
        onAccepted: tab.importPicked(selectedFiles.map(u => u.toString()))
    }

    /// The requests of the one-file imports under way.
    property var songImportRequests: []

    /// One file imports at once (told of once it is read). Several open the
    /// window that asks which.
    function importPicked(paths) {
        if (paths.length > 1) {
            const chooser = songImportLoader.load() as SongImportDialog
            chooser.openFor(paths)
        } else
            tab.songImportRequests = tab.songImportRequests.concat(
                        [tab.session.library.importSongs(paths)])
    }

    readonly property Connections _songImports: Connections {
        target: tab.session ? tab.session.library : null
        function onSongsImported(requestId, result) {
            if (tab.songImportRequests.indexOf(requestId) < 0)
                return
            tab.songImportRequests = tab.songImportRequests.filter(id => id !== requestId)
            tab.reportImport(result)
        }
    }

    /// Say what an import could not do: a file it could not read, and what it
    /// left out of a song it did. A clean import says nothing; the songs are
    /// in the list.
    function reportImport(result) {
        const said = (result.errors || []).concat(result.warnings || [])
        if (said.length === 0)
            return
        importReport.title = result.count === 0 ? qsTr("Nothing was imported")
                           : qsTr("%n song(s) imported", "", result.count)
        importReport.ask(said.join("\n"))
    }

    LazyLoader {
        id: songImportLoader
        objectName: "SongImportDialog"
        sourceComponent: SongImportDialog {
            session: tab.session
            onImported: result => tab.reportImport(result)
        }
    }

    LazyLoader {
        id: sheetExportLoader
        objectName: "ExportSongSheetsDialog"
        sourceComponent: ExportSongSheetsDialog {
            session: tab.session
            onChosen: function (options, target) {
                tab._start(options, target)
            }
        }
    }

    AppDialog {
        id: importReport
        objectName: "songImportReport"
        acknowledge: true
    }
}
