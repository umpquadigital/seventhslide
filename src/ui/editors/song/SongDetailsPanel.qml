pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// Details page of the song editor (library songs only): two tables in dark
// wells laid out as Settings > Bibles and Stacks are, with Remove and Add
// over each (and Move over the authors, whose order is how they read). The
// authors: a name, then a column of check boxes for each
// credit (Words, Music, Translation, Arrangement, Other); a double click on a
// name edits it in place. Then the music: the key the chords are written
// in, the key it is played in and a capo, and the meter. The songbooks: a book, the
// song's number in it and the tune it is set to there, each edited in place
// (a double click, Tab to the next), in the order they were added. Then
// the copyright and CCLI number. Each well keeps its height, however many
// rows it holds, and scrolls those past it. The song is SongEditState
// (`dialog`).
ScrollPage {
    id: panel

    /// The song editor's state. Every `panel.dialog.` below is this panel's
    /// interface to it.
    required property SongEditState dialog
    /// The author whose name is open for editing, or -1.
    property int editingIndex: -1
    /// The songbook with a cell open for editing, or -1, and which cell
    /// ("name", "entry" or "tune").
    property int editingSongbook: -1
    property string editingField: ""
    /// A credit's column, header and rows alike: all as wide as the widest
    /// name (with a column head's padding), and no narrower than 98, so the
    /// check marks stay evenly spaced in any language.
    readonly property int roleW: {
        let widest = 0
        for (const option of panel.dialog.authorRoleOptions)
            widest = Math.max(widest, Math.ceil(roleHeadMetrics.advanceWidth(option.label)))
        return Math.max(98, widest + 20)
    }
    /// The songbooks' Number and Tune columns.
    readonly property int numberW: 96
    readonly property int tuneW: 190
    /// A songbook's cells, in Tab order.
    readonly property var songbookFields: ["name", "entry", "tune"]
    /// How many rows each well shows. The wells keep that height whatever
    /// they hold, so the page below them stays put: fewer rows leave room,
    /// more scroll within the well.
    readonly property int authorRows: 4
    readonly property int songbookRows: 3

    /// Under the Key field: why text that names no key is kept, or the key
    /// the chords suggest for a blank one.
    readonly property string keyHint: {
        const view = panel.dialog.keyView
        if (view.suggested.length)
            return qsTr("The chords suggest %1").arg(view.suggestedLabel)
        if (!view.readable && panel.dialog.keyText.trim().length)
            return qsTr("Not a key such as G or F♯m: it shows as typed")
        return ""
    }
    /// Under Play in: how far it is moved from how the chords are written.
    readonly property string playHint: {
        const view = panel.dialog.keyView
        if (!view.moved)
            return qsTr("As the chords are written")
        const by = panel.dialog.offsetText(view.offset)
        return view.readable ? qsTr("%1 from %2").arg(by).arg(view.written)
                             : qsTr("%1 from as written").arg(by)
    }

    /// The height of ``well`` showing ``rows`` of ``list``'s rows: its edges,
    /// the column heads (``head``), the rows' inset above and below, and the
    /// rows with the gaps between.
    function wellHeight(well, head, list, rows) {
        return 2 * well.edge + head.implicitHeight + list.topMargin + list.bottomMargin
                + rows * Style.groupRowH + (rows - 1) * list.spacing
    }

    /// Where row ``index`` is after rows ``first``..``last`` moved to before
    /// row ``to`` (as a model's ``rowsMoved`` says), or -1 for -1.
    function movedRow(index, first, last, to) {
        const span = last - first + 1
        if (index < 0)
            return index
        if (index >= first && index <= last)
            return to > last ? index + to - last - 1 : index - (first - to)
        if (to > last && index > last && index < to)
            return index - span
        if (to < first && index >= to && index < first)
            return index + span
        return index
    }

    /// Open author ``index``'s name. Picking it can let go of a row above it
    /// (one added and left empty), so the row opened is the one picked.
    function beginEdit(index) {
        panel.dialog.selectAuthor(index)
        panel.editingIndex = panel.dialog.selectedAuthorIndex
    }

    /// Author ``index``'s name closes with ``text``. The model notifies a
    /// rename in place, so it is applied at once (Bibles and Stacks wait a
    /// moment because their lists rebuild).
    function endEdit(index, text) {
        if (panel.editingIndex !== index)
            return
        panel.editingIndex = -1
        panel.dialog.finishAuthorName(index, text)
    }

    /// Open songbook ``index``'s ``field``.
    function beginSongbookEdit(index, field) {
        panel.dialog.selectSongbook(index)
        panel.editingSongbook = panel.dialog.selectedSongbookIndex
        panel.editingField = field
    }

    /// Songbook ``index``'s ``field`` closes with ``text``; a songbook left
    /// with nothing in it goes.
    function endSongbookEdit(index, field, text) {
        if (panel.editingSongbook !== index || panel.editingField !== field)
            return
        panel.editingSongbook = -1
        panel.editingField = ""
        panel.dialog.finishSongbookField(index, field, text)
    }

    /// Tab in songbook ``index``'s ``field``: keep ``text`` and open the next
    /// cell of the row (the one before, ``backward``), or close at its ends.
    function tabSongbook(index, field, text, backward) {
        const at = panel.songbookFields.indexOf(field) + (backward ? -1 : 1)
        if (at < 0 || at >= panel.songbookFields.length) {
            panel.endSongbookEdit(index, field, text)
            return
        }
        panel.dialog.setSongbookField(index, field, text)
        panel.editingField = panel.songbookFields[at]
    }

    // A new author opens with the cursor in its name, a new songbook in its
    // book's.
    Connections {
        target: panel.dialog
        function onAuthorAdded(index) {
            panel.editingIndex = index
            authorList.positionViewAtIndex(index, ListView.End)
        }
        function onSongbookAdded(index) {
            panel.editingSongbook = index
            panel.editingField = "name"
            songbookList.positionViewAtIndex(index, ListView.End)
        }
        // The row picked stays in view, picked from outside the well or
        // moved up or down past its edge.
        function onSelectedAuthorIndexChanged() {
            if (panel.dialog.selectedAuthorIndex >= 0)
                authorList.positionViewAtIndex(panel.dialog.selectedAuthorIndex, ListView.Contain)
        }
        function onSelectedSongbookIndexChanged() {
            if (panel.dialog.selectedSongbookIndex >= 0)
                songbookList.positionViewAtIndex(panel.dialog.selectedSongbookIndex,
                                                 ListView.Contain)
        }
    }
    // A cell open for editing follows its row when rows above go or rows
    // move, and closes with its row. A move reopens it with the row's text:
    // the wells' buttons take the keyboard first, so what was typed is kept
    // before they move a row.
    Connections {
        target: panel.dialog.authorModel
        function onRowsMoved(parent, first, last, destination, row) {
            panel.editingIndex = panel.movedRow(panel.editingIndex, first, last, row)
        }
        function onRowsRemoved(parent, first, last) {
            if (panel.editingIndex > last)
                panel.editingIndex -= last - first + 1
            else if (panel.editingIndex >= first)
                panel.editingIndex = -1
        }
    }
    Connections {
        target: panel.dialog.songbookModel
        function onRowsRemoved(parent, first, last) {
            if (panel.editingSongbook > last) {
                panel.editingSongbook -= last - first + 1
            } else if (panel.editingSongbook >= first) {
                panel.editingSongbook = -1
                panel.editingField = ""
            }
        }
    }

    // A column head's type (TableColumnHead), to measure the credits' names.
    FontMetrics {
        id: roleHeadMetrics
        font.pixelSize: Style.fontBody
        font.bold: true
    }

    PageHeader {
        width: panel.columnWidth
        title: qsTr("Details")
        text: qsTr("Who wrote the song and what for, its key and meter, the hymnals it is in, "
                   + "and the copyright line and CCLI number that can show on screen.")
    }

    // Move, Remove for the author picked, and Add, over the well. Each takes
    // the keyboard on press, so a name being typed is kept before it acts.
    GroupHeading {
        text: qsTr("Authors")
        tools: [
            AppButton {
                objectName: "authorUp"
                size: "control"
                takesFocus: true
                iconSource: Icons.url("up", ink)
                enabled: panel.dialog.canMoveAuthor(-1)
                onClicked: panel.dialog.moveAuthor(-1)
            },
            AppButton {
                objectName: "authorDown"
                size: "control"
                takesFocus: true
                iconSource: Icons.url("down", ink)
                enabled: panel.dialog.canMoveAuthor(1)
                onClicked: panel.dialog.moveAuthor(1)
            },
            AppButton {
                objectName: "authorRemove"
                size: "control"
                takesFocus: true
                iconSource: Icons.url("trash", ink)
                enabled: panel.dialog.hasAuthorSelection
                onClicked: panel.dialog.removeAuthor(panel.dialog.selectedAuthorIndex)
            },
            AppButton {
                objectName: "authorAdd"
                size: "control"
                takesFocus: true
                primary: true
                label: qsTr("Add")
                iconSource: Icons.url("plus", ink)
                onClicked: panel.dialog.addAuthor()
            }
        ]
    }
    ListWell {
        id: authorWell
        width: panel.columnWidth
        height: panel.wellHeight(authorWell, authorHead, authorList, panel.authorRows)

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            // The columns' names are the well's bar.
            showHeader: false

            TableHeaderBar {
                id: authorHead
                rightInset: Style.scrollGutter(authorList)

                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Name")
                }
                Repeater {
                    model: panel.dialog.authorRoleOptions
                    delegate: RowLayout {
                        id: roleHead
                        required property int index
                        required property var modelData
                        Layout.fillHeight: true
                        spacing: 0
                        TableGroove {}
                        // The last column reaches the well's edge past the
                        // rows' inset.
                        TableColumnHead {
                            Layout.preferredWidth: panel.roleW
                                                   + (roleHead.index === panel.dialog.authorRoleOptions.length - 1 ? 6 : 0)
                            label: roleHead.modelData.label
                            centered: true
                        }
                    }
                }
            }

            ListView {
                id: authorList
                Layout.fillWidth: true
                Layout.fillHeight: true
                // The bar a gap in from the well's edge, as the Library's is.
                Layout.rightMargin: Style.scrollGap
                // Inset and apart, as the settings tables' rows are.
                topMargin: 6
                bottomMargin: 6
                leftMargin: 6
                rightMargin: Style.scrollGutter(authorList)
                spacing: 3
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                // The page scrolls past a table that fits.
                interactive: contentHeight > height
                // No current item of the view's own: it would build a second
                // row for a new author, whose name cell would take the
                // keyboard from the first.
                currentIndex: -1
                model: panel.dialog.authorModel
                ScrollBar.vertical: AppScrollBar {}

                delegate: TableRow {
                    id: author
                    required property int index
                    required property string name
                    required property var credits

                    implicitHeight: Style.groupRowH
                    selected: panel.dialog.selectedAuthorIndex === author.index
                    onClicked: panel.dialog.selectAuthor(author.index)
                    onDoubleClicked: function (x) {
                        if (x < nameCell.width)
                            panel.beginEdit(author.index)
                    }

                    TableTextCell {
                        id: nameCell
                        Layout.fillWidth: true
                        text: author.name
                        open: panel.editingIndex === author.index
                        escapeKeeps: true
                        ink: Style.textBright
                        bold: true
                        onCommitted: function (text) { panel.endEdit(author.index, text) }
                    }
                    // A check box for each credit, the whole cell its target.
                    Repeater {
                        model: panel.dialog.authorRoleOptions
                        delegate: RowLayout {
                            id: roleCell
                            required property var modelData
                            Layout.fillHeight: true
                            spacing: 0
                            TableGroove {}
                            Item {
                                Layout.preferredWidth: panel.roleW
                                Layout.fillHeight: true
                                CheckMark {
                                    anchors.centerIn: parent
                                    checked: panel.dialog.hasRole(author.credits,
                                                                  roleCell.modelData.key)
                                }
                                MouseArea {
                                    id: roleArea
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    // Takes the focus from a name open for
                                    // editing, which keeps its edit.
                                    onPressed: roleArea.forceActiveFocus()
                                    onClicked: panel.dialog.toggleAuthorRole(author.index,
                                                                             roleCell.modelData.key)
                                }
                            }
                        }
                    }
                }

                // A short well: the note sits close under the bar.
                EmptyListNote {
                    visible: authorList.count === 0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 14
                    topPadding: 10
                    spacing: 4
                    title: qsTr("No authors yet")
                    hint: qsTr("Use Add to credit who wrote the words or music.")
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Music")
    }
    GroupList {
        width: panel.columnWidth

        // The key the chords are written in. Text that names no key is
        // kept, with a word on what that means; a blank one offers the key
        // the chords suggest.
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Key")
                hint: panel.keyHint
                hintInk: panel.dialog.keyView.readable || !panel.dialog.keyText.trim().length
                         ? Style.textHint : Style.textWarning
                Row {
                    spacing: 6
                    AppButton {
                        objectName: "useSuggestedKey"
                        size: "control"
                        visible: panel.dialog.keyView.suggested.length > 0
                        label: qsTr("Use %1").arg(panel.dialog.keyView.suggestedLabel)
                        onClicked: panel.dialog.useSuggestedKey()
                    }
                    DialogField {
                        implicitWidth: Style.fieldShortW
                        escapeClearsFocus: true
                        text: panel.dialog.keyText
                        // None beside a suggestion, which it would read as.
                        placeholder: panel.dialog.keyView.suggested.length ? "" : qsTr("G")
                        onEdited: function (v) { panel.dialog.keyText = v }
                    }
                }
            }
        }
        // The key it is played in, a semitone a step from how the chords
        // are written; the chords in the lyrics stay as written.
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Play in")
                hint: panel.playHint
                Row {
                    spacing: 6
                    AppButton {
                        objectName: "playReset"
                        size: "control"
                        visible: panel.dialog.keyView.moved
                        label: qsTr("As written")
                        onClicked: panel.dialog.resetTranspose()
                    }
                    AppButton {
                        objectName: "playDown"
                        size: "control"
                        iconSource: Icons.url("down", ink)
                        onClicked: panel.dialog.stepTranspose(-1)
                    }
                    Text {
                        objectName: "playKey"
                        // Room for the widest key, "F♯m", or a move, "+11".
                        width: 44
                        height: Style.controlH
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: panel.dialog.keyView.playing.length
                              ? panel.dialog.keyView.playing
                              : panel.dialog.offsetText(panel.dialog.keyView.offset)
                        color: Style.textBright
                        font.pixelSize: Style.fontBody
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    AppButton {
                        objectName: "playUp"
                        size: "control"
                        iconSource: Icons.url("up", ink)
                        onClicked: panel.dialog.stepTranspose(1)
                    }
                }
            }
        }
        // Only for a key with two names, such as F♯ and G♭.
        GroupRow {
            visible: panel.dialog.keyView.spellings.length > 0
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Name the key")
                SegmentedControl {
                    objectName: "playSpelling"
                    // As wide as the Key field over it, the names sharing it.
                    width: Style.fieldShortW
                    stretch: true
                    options: panel.dialog.keyView.spellings.map(choice => choice.label)
                    current: Math.max(0, panel.dialog.keyView.spellings.findIndex(
                                          choice => choice.label === panel.dialog.keyView.playing))
                    onChosen: function (index) {
                        panel.dialog.playSpelling = panel.dialog.keyView.spellings[index].value
                    }
                }
            }
        }
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Capo")
                hint: panel.dialog.keyView.shapes.length
                      ? qsTr("Plays %1 shapes").arg(panel.dialog.keyView.shapes)
                      : panel.dialog.capoFret > 0 ? "" : qsTr("No capo")
                NumberField {
                    objectName: "capoField"
                    compact: true
                    height: Style.controlH
                    fieldWidth: Style.fieldShortW
                    minValue: 0
                    maxValue: SongKeys.maxCapo
                    live: true
                    tabFocus: true
                    value: panel.dialog.capoFret
                    onCommit: function (n) { panel.dialog.capoFret = n }
                }
            }
        }
        // Writes the chords out as they are played, so the song is no longer
        // moved; asked first.
        GroupRow {
            visible: panel.dialog.keyView.moved
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Rewrite chords")
                hint: panel.dialog.keyView.readable
                      ? qsTr("Write every chord as played in %1, and make that the key")
                            .arg(panel.dialog.keyView.playing)
                      : qsTr("Write every chord as it is played")
                AppButton {
                    objectName: "rewriteChords"
                    size: "control"
                    label: qsTr("Rewrite…")
                    onClicked: panel.dialog.askChordRewrite()
                }
            }
        }
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Meter")
                DialogField {
                    implicitWidth: Style.fieldMediumW
                    escapeClearsFocus: true
                    text: panel.dialog.meterText
                    placeholder: qsTr("8.7.8.7 D")
                    onEdited: function (v) { panel.dialog.meterText = v }
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Songbooks")
        tools: [
            AppButton {
                objectName: "songbookRemove"
                size: "control"
                takesFocus: true
                iconSource: Icons.url("trash", ink)
                enabled: panel.dialog.hasSongbookSelection
                onClicked: panel.dialog.removeSongbook(panel.dialog.selectedSongbookIndex)
            },
            AppButton {
                objectName: "songbookAdd"
                size: "control"
                takesFocus: true
                primary: true
                label: qsTr("Add")
                iconSource: Icons.url("plus", ink)
                onClicked: panel.dialog.addSongbook()
            }
        ]
    }
    ListWell {
        id: songbookWell
        width: panel.columnWidth
        height: panel.wellHeight(songbookWell, songbookHead, songbookList, panel.songbookRows)

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            TableHeaderBar {
                id: songbookHead
                rightInset: Style.scrollGutter(songbookList)

                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Songbook")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: panel.numberW
                    label: qsTr("Number")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: panel.tuneW + 6
                    label: qsTr("Tune")
                }
            }

            ListView {
                id: songbookList
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.rightMargin: Style.scrollGap
                topMargin: 6
                bottomMargin: 6
                leftMargin: 6
                rightMargin: Style.scrollGutter(songbookList)
                spacing: 3
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: contentHeight > height
                // As the authors' list: a new row is built once.
                currentIndex: -1
                model: panel.dialog.songbookModel
                ScrollBar.vertical: AppScrollBar {}

                delegate: TableRow {
                    id: book
                    required property int index
                    required property string name
                    required property string entry
                    required property string tune

                    implicitHeight: Style.groupRowH
                    selected: panel.dialog.selectedSongbookIndex === book.index
                    onClicked: panel.dialog.selectSongbook(book.index)
                    onDoubleClicked: function (x) {
                        const field = x < entryCell.x ? "name" : x < tuneCell.x ? "entry" : "tune"
                        panel.beginSongbookEdit(book.index, field)
                    }

                    TableTextCell {
                        id: bookCell
                        Layout.fillWidth: true
                        text: book.name
                        open: panel.editingSongbook === book.index && panel.editingField === "name"
                        escapeKeeps: true
                        tabMoves: true
                        ink: Style.textBright
                        bold: true
                        onCommitted: function (text) { panel.endSongbookEdit(book.index, "name", text) }
                        onTabbed: function (text, backward) {
                            panel.tabSongbook(book.index, "name", text, backward)
                        }
                    }
                    TableGroove {}
                    TableTextCell {
                        id: entryCell
                        Layout.preferredWidth: panel.numberW
                        text: book.entry
                        open: panel.editingSongbook === book.index && panel.editingField === "entry"
                        escapeKeeps: true
                        tabMoves: true
                        onCommitted: function (text) { panel.endSongbookEdit(book.index, "entry", text) }
                        onTabbed: function (text, backward) {
                            panel.tabSongbook(book.index, "entry", text, backward)
                        }
                    }
                    TableGroove {}
                    TableTextCell {
                        id: tuneCell
                        Layout.preferredWidth: panel.tuneW
                        text: book.tune
                        open: panel.editingSongbook === book.index && panel.editingField === "tune"
                        escapeKeeps: true
                        tabMoves: true
                        onCommitted: function (text) { panel.endSongbookEdit(book.index, "tune", text) }
                        onTabbed: function (text, backward) {
                            panel.tabSongbook(book.index, "tune", text, backward)
                        }
                    }
                }

                // A short well: the note sits close under the bar.
                EmptyListNote {
                    visible: songbookList.count === 0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 14
                    topPadding: 10
                    spacing: 4
                    title: qsTr("In no songbooks yet")
                    hint: qsTr("Use Add for each hymnal the song is in.")
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Copyright")
    }
    GroupList {
        width: panel.columnWidth

        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Copyright")
                DialogField {
                    implicitWidth: Style.fieldLongW
                    escapeClearsFocus: true
                    text: panel.dialog.copyrightText
                    placeholder: qsTr("Public domain")
                    onEdited: function (v) { panel.dialog.copyrightText = v }
                }
            }
        }
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("CCLI song number")
                DialogField {
                    implicitWidth: Style.fieldShortW
                    escapeClearsFocus: true
                    text: panel.dialog.ccliSongNumber
                    placeholder: qsTr("7201044")
                    onEdited: function (v) { panel.dialog.ccliSongNumber = v }
                }
            }
        }
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Show on screen via token")
                ToggleSwitch {
                    checked: panel.dialog.showCopyright
                    onToggled: panel.dialog.showCopyright = !panel.dialog.showCopyright
                }
            }
        }
    }

    Item {
        width: panel.columnWidth
        height: 12
    }
}
