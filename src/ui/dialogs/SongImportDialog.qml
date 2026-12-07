pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Import songs: several files picked at once, read but not yet saved. One row
// for each song, checked to begin with, and for each file that gave none,
// saying why; the format each was read as on the right. Import saves what is
// checked; Cancel saves nothing. A song's words are for the song editor, after.
AppDialog {
    id: root

    required property SessionFacade session

    /// ``LibraryController::readSongFiles``' rows.
    property var rows: []
    /// The ``row`` of each song ticked.
    readonly property alias chosen: songTicks.chosen

    /// What importing the chosen songs came to: ``importReadSongs``' result.
    signal imported(var result)

    /// The read under way (``readSongFiles``), or -1.
    property real readRequest: -1

    /// Read the files at ``paths`` and show what they hold, once read.
    function openFor(paths) {
        root.readRequest = root.session.library.readSongFiles(paths)
    }

    readonly property Connections _reads: Connections {
        target: root.session ? root.session.library : null
        function onSongFilesRead(requestId, rows) {
            if (requestId !== root.readRequest)
                return
            root.readRequest = -1
            root.rows = rows
            songTicks.reset()
            // None at all is an error the library has reported.
            root.open = root.rows.length > 0
        }
    }

    function discardRead() {
        root.session.library.discardReadSongs()
    }

    title: qsTr("Import songs")
    cardWidth: Style.modalWideW
    maxCardHeight: Math.min(500, root.height - 80)
    closeOnScrim: false
    acceptLabel: qsTr("Import songs")
    acceptEnabled: root.chosen.length > 0
    onAccepted: root.imported(root.session.library.importReadSongs(root.chosen))
    // After ``accepted``, which closing comes before.
    onClosed: Qt.callLater(root.discardRead)

    TickList {
        id: songTicks
        objectName: "songImportTicks"
        rows: root.rows
        keyOf: row => row.row
        tickableOf: row => row.importable
        titleOf: row => row.title
        subtitleOf: row => row.note
        subtitleInkOf: row => Style.textWarning
        noteOf: row => row.format
        allLabel: qsTr("All songs")
        countText: qsTr("%1 of %2 selected").arg(songTicks.chosen.length).arg(songTicks.tickable.length)
        allName: "songImportAll"
        listName: "songImportList"
    }
}
