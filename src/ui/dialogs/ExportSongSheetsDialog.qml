import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import SeventhSlide

// Export songs as sheets to print, from the Songs tab: whether the chords are
// printed over the words, the order the sections are printed in (each once,
// as the verses list has them, or as an arrangement plays them), and, for
// several songs, one PDF or one per song. Then where it goes. The tab starts
// the export with what was chosen (``chosen``) and hears how it went from
// session.exporter.
AppDialog {
    id: root

    required property SessionFacade session
    /// What the PDF is named for (a song's title, "Songs").
    property string fileTitle: ""
    /// How many songs are exported.
    property int songCount: 1
    /// What the songs offer (session.exporter.songSheetChoices).
    property var choices: ({})

    // Kept from one export to the next, as far as the songs allow.
    property bool chords: true
    /// "listed", or "arranged:<arrangement id>" ("arranged:" for each song's
    /// own play order, which is its current arrangement's). An arrangement
    /// by id is one song's, so it is not kept for the next export.
    property string order: "listed"
    property bool separate: false

    readonly property bool offersChords: !!root.choices.chords
    readonly property bool offersOrder: !!root.choices.arranged
    readonly property var orderOptions: {
        const options = [{ value: "listed", label: qsTr("As in the verses list") }]
        if (!root.offersOrder)
            return options
        const arrangements = root.choices.arrangements || []
        if (arrangements.length === 0) {
            options.push({ value: "arranged:",
                           label: root.songCount > 1 ? qsTr("As each song is arranged")
                                                     : qsTr("As arranged") })
        }
        // The one the song plays now first, as its own play order.
        const sorted = arrangements.filter(a => !!a.active).concat(arrangements.filter(a => !a.active))
        for (let i = 0; i < sorted.length; ++i) {
            // A name may be empty (SongEditState.loadThemeMap).
            const name = String(sorted[i].name || SongText.defaultArrangementName)
            options.push({ value: "arranged:" + (sorted[i].active ? "" : String(sorted[i].id)),
                           label: qsTr("Arrangement: %1").arg(name === SongText.defaultArrangementName
                                                                  ? qsTr("Default") : name) })
        }
        return options
    }

    /// Export with ``options`` (as session.exporter.exportSongSheets takes
    /// them) to ``target``: the PDF, or the folder for a PDF per song.
    signal chosen(var options, string target)

    title: qsTr("Export as sheets to print")
    acceptLabel: qsTr("Export…")
    danger: false

    /// Ask, saying what will be exported (``what``), for ``count`` songs that
    /// offer ``choices``, naming the file for ``fileTitle``.
    function openFor(what, fileTitle, choices, count) {
        root.fileTitle = fileTitle
        root.songCount = count
        root.choices = choices
        if (root.order !== "listed" && root.order !== "arranged:")
            root.order = "arranged:"
        if (!root.orderOptions.some(o => o.value === root.order))
            root.order = "listed"
        root.ask(what)
    }

    function options() {
        const arranged = root.order.startsWith("arranged:")
        return {
            chords: root.offersChords && root.chords,
            order: arranged ? "arranged" : "listed",
            arrangement: arranged ? root.order.substring("arranged:".length) : "",
            separate: root.songCount > 1 && root.separate
        }
    }

    onAccepted: {
        if (root.songCount > 1 && root.separate) {
            folderDialog.currentFolder = root.session.exporter.lastFolder
            folderDialog.open()
        } else {
            saveDialog.selectedFile = root.session.exporter.suggestedFileWith(root.fileTitle, ".pdf")
            saveDialog.open()
        }
    }

    FormRow {
        Layout.fillWidth: true
        label: qsTr("Chords")
        hint: root.offersChords ? qsTr("Over the words, in the key each song is played in.")
                                : (root.songCount > 1 ? qsTr("These songs have no chords.")
                                                      : qsTr("This song has no chords."))
        ToggleSwitch {
            objectName: "sheetChords"
            checked: root.offersChords && root.chords
            enabled: root.offersChords
            opacity: enabled ? 1 : Style.offOpacity
            onToggled: root.chords = !root.chords
        }
    }

    FormRow {
        Layout.fillWidth: true
        label: qsTr("Verses")
        hint: root.order === "listed" ? qsTr("Each verse once, in the order the verses list has them.")
                                      : qsTr("In play order: a chorus is printed each time it is sung.")
        OptionField {
            objectName: "sheetOrder"
            implicitWidth: Style.fieldLongW
            enabled: root.offersOrder
            options: root.orderOptions
            value: root.order
            onPicked: function (value) { root.order = value }
        }
    }

    FormRow {
        Layout.fillWidth: true
        visible: root.songCount > 1
        label: qsTr("Files")
        hint: root.separate ? qsTr("A PDF named for each song, into a folder.")
                            : qsTr("Each song starts on a new page.")
        SegmentedControl {
            objectName: "sheetFiles"
            options: [qsTr("One PDF"), qsTr("A PDF per song")]
            current: root.separate ? 1 : 0
            onChosen: function (index) { root.separate = index === 1 }
        }
    }

    FileDialog {
        id: saveDialog
        title: qsTr("Export as sheets to print")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("PDF files (*.pdf)")]
        defaultSuffix: "pdf"
        onAccepted: root.chosen(root.options(), saveDialog.selectedFile.toString())
    }

    FolderDialog {
        id: folderDialog
        title: qsTr("Export a PDF per song to a folder")
        onAccepted: root.chosen(root.options(), folderDialog.selectedFolder.toString())
    }
}
