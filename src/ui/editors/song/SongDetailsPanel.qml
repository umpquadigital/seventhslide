pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../../js/Reorder.js" as Reorder

// Details page of the song editor (library songs only): the song's authors and
// songbooks, one list at a time in a well; its music and copyright, beside the
// well or under it in a narrow window; and its topics, under both. A double
// click edits a name or a songbook's cell in place, and Tab goes along a
// songbook's cells. Authors read in the order the operator gives them. The
// song is SongEditState (`dialog`).
ScrollPage {
    id: panel

    /// The song editor's state.
    required property SongEditState dialog
    // Its columns are as wide with a scrollbar as without.
    stickyGutter: false
    /// The well holds the authors; otherwise the songbooks.
    property bool showsAuthors: true
    /// The author whose name is open for editing, or -1.
    property int editingIndex: -1
    /// The songbook with a cell open for editing, or -1, and which cell
    /// ("name", "entry" or "tune").
    property int editingSongbook: -1
    property string editingField: ""
    /// A name or a songbook cell is open for typing, or a topic is typed and
    /// not added yet: it is kept when it closes, Save closing it too.
    readonly property bool typing: panel.editingIndex >= 0 || panel.editingSongbook >= 0
                                   || topicField.typing
    /// The well and the forms stand side by side where both have the room.
    readonly property bool sideBySide: panel.columnWidth >= 720
    readonly property int columnGap: 24
    readonly property int formsW: panel.sideBySide ? 324 : panel.columnWidth
    readonly property int listW: panel.sideBySide
                                  ? panel.columnWidth - panel.formsW - panel.columnGap
                                  : panel.columnWidth
    readonly property int creditsW: 184
    /// The fields for a line of text (meter, copyright); a key, a fret or a
    /// number has a short one.
    readonly property int lineW: panel.sideBySide ? 200 : Style.fieldLongW
    /// The songbooks' Number and Tune columns.
    readonly property int numberW: 68
    readonly property int tuneW: 116
    /// A songbook's cells, in Tab order.
    readonly property var songbookFields: ["name", "entry", "tune"]
    /// The well's height, whatever it holds: beside the forms, down to where
    /// they end; over them, six rows.
    readonly property int wellH: panel.sideBySide
                                 ? forms.height - listHead.height
                                 : 2 * well.edge + authorHead.implicitHeight + 2 * Style.wellPad
                                   + 6 * Style.groupRowH + 5 * Style.listGap

    /// Show the authors, or the songbooks, in the well. A cell open for editing
    /// loses the focus first, which keeps what was typed. Chosen from the
    /// keyboard, the tabs keep the focus.
    function showList(authors) {
        if (!listTabs.activeFocus)
            panel.forceActiveFocus()
        panel.showsAuthors = authors
    }

    /// Open author ``index``'s name. Picking it can let go of a row above it
    /// (one added and left empty), so the row opened is the one picked.
    function beginEdit(index) {
        panel.dialog.authorModel.pick(index)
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
        panel.dialog.songbookModel.pick(index)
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
            panel.showsAuthors = true
            panel.editingIndex = index
            authorList.positionViewAtIndex(index, ListView.End)
        }
        function onSongbookAdded(index) {
            panel.showsAuthors = false
            panel.editingSongbook = index
            panel.editingField = "name"
            songbookList.positionViewAtIndex(index, ListView.End)
        }
        // Each song opens on its authors.
        function onOpenChanged() { panel.showsAuthors = true }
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
    // the well's buttons take the keyboard first, so what was typed is kept
    // before they move a row.
    Connections {
        target: panel.dialog.authorModel
        function onRowsMoved(parent, first, last, destination, row) {
            panel.editingIndex = Reorder.indexAfterRowsMoved(panel.editingIndex, first, last, row)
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

    PageHeader {
        id: header
        width: panel.columnWidth
        title: qsTr("Details")
        text: qsTr("The song’s authors and songbooks, its key and meter, its copyright, and the "
                   + "topics that group it.")
    }

    Grid {
        columns: panel.sideBySide ? 2 : 1
        columnSpacing: panel.columnGap

        Column {
            width: panel.listW

            // Which table the well holds, and for it, over the well: Move,
            // Remove for the row picked, and Add. Each takes the keyboard on
            // press, so a cell being typed is kept before it acts.
            Item {
                id: listHead
                width: panel.listW
                // Spaced as a GroupHeading is.
                height: musicHead.topGap + Style.controlH + musicHead.bottomGap

                SegmentedControl {
                    id: listTabs
                    objectName: "listTabs"
                    y: musicHead.topGap
                    accessibleName: qsTr("List")
                    options: [qsTr("Authors"), qsTr("Songbooks")]
                    current: panel.showsAuthors ? 0 : 1
                    onChosen: function (index) { panel.showList(index === 0) }
                }
                Row {
                    y: musicHead.topGap
                    anchors.right: parent.right
                    spacing: 6

                    AppButton {
                        objectName: "authorUp"
                        hint: qsTr("Move up")
                        visible: panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        icon: "up"
                        enabled: panel.dialog.canMoveAuthor(-1)
                        onClicked: panel.dialog.moveAuthor(-1)
                    }
                    AppButton {
                        objectName: "authorDown"
                        hint: qsTr("Move down")
                        visible: panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        icon: "down"
                        enabled: panel.dialog.canMoveAuthor(1)
                        onClicked: panel.dialog.moveAuthor(1)
                    }
                    AppButton {
                        objectName: "authorRemove"
                        hint: qsTr("Remove author")
                        visible: panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        icon: "trash"
                        enabled: panel.dialog.hasAuthorSelection
                        onClicked: panel.dialog.authorModel.remove(panel.dialog.selectedAuthorIndex)
                    }
                    AppButton {
                        objectName: "authorAdd"
                        visible: panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        primary: true
                        label: qsTr("Add")
                        icon: "plus"
                        onClicked: panel.dialog.addAuthor()
                    }
                    AppButton {
                        objectName: "songbookRemove"
                        hint: qsTr("Remove songbook")
                        visible: !panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        icon: "trash"
                        enabled: panel.dialog.hasSongbookSelection
                        onClicked: panel.dialog.songbookModel.remove(panel.dialog.selectedSongbookIndex)
                    }
                    AppButton {
                        objectName: "songbookAdd"
                        visible: !panel.showsAuthors
                        size: "control"
                        takesFocus: true
                        primary: true
                        label: qsTr("Add")
                        icon: "plus"
                        onClicked: panel.dialog.addSongbook()
                    }
                }
            }
            ListWell {
                id: well
                width: panel.listW
                height: panel.wellH

                WellPane {
                    visible: panel.showsAuthors

                    TableHeaderBar {
                        id: authorHead
                        rightInset: Style.scrollGutter(authorList)

                        TableColumnHead {
                            Layout.fillWidth: true
                            label: qsTr("Name")
                        }
                        TableGroove {}
                        // The last column reaches the well's edge past the
                        // rows' inset.
                        TableColumnHead {
                            Layout.preferredWidth: panel.creditsW + 6
                            label: qsTr("Credits")
                        }
                    }

                    WellList {
                        id: authorList
                        // The page scrolls past a table that fits.
                        interactive: contentHeight > height
                        // No current item of the view's own: it would build a
                        // second row for a new author, whose name cell would take
                        // the keyboard from the first.
                        currentIndex: -1
                        model: panel.dialog.authorModel
                        shortWell: true
                        emptyTitle: qsTr("No authors yet")
                        emptyHint: qsTr("Use Add to credit who wrote the words or music.")

                        delegate: TableRow {
                            id: author
                            required property int index
                            required property string name
                            required property var credits

                            implicitHeight: Style.groupRowH
                            selected: panel.dialog.selectedAuthorIndex === author.index
                            onClicked: panel.dialog.authorModel.pick(author.index)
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
                            TableGroove {}
                            ChecklistField {
                                id: creditsField
                                objectName: "authorCredits"
                                accessibleName: qsTr("%1, credits").arg(author.name)
                                Layout.preferredWidth: panel.creditsW - 12
                                Layout.leftMargin: 6
                                Layout.rightMargin: 6
                                noneText: qsTr("No credit")
                                model: SongText.authorRoles.map(role => ({ id: role.key,
                                                                          label: role.label }))
                                checkedIds: author.credits.map(credit => credit.type)
                                onToggled: function (type) {
                                    panel.dialog.toggleAuthorRole(author.index, type)
                                }
                                // Picks its author, after a name open in
                                // another row has closed: one left empty
                                // takes its row away, which changes the index.
                                onOpenChanged: {
                                    if (creditsField.open)
                                        Qt.callLater(creditsField.pickAuthor)
                                }
                                function pickAuthor() {
                                    panel.dialog.authorModel.pick(author.index)
                                }
                            }
                        }
                    }
                }
                WellPane {
                    visible: !panel.showsAuthors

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

                    WellList {
                        id: songbookList
                        interactive: contentHeight > height
                        // As the authors' list: a new row is built once.
                        currentIndex: -1
                        model: panel.dialog.songbookModel
                        shortWell: true
                        emptyTitle: qsTr("In no songbooks yet")
                        emptyHint: qsTr("Use Add for each hymnal the song is in.")

                        delegate: TableRow {
                            id: book
                            required property int index
                            required property string name
                            required property string entry
                            required property string tune

                            implicitHeight: Style.groupRowH
                            selected: panel.dialog.selectedSongbookIndex === book.index
                            onClicked: panel.dialog.songbookModel.pick(book.index)
                            onDoubleClicked: function (x) {
                                const field = x < entryCell.x ? "name" : x < tuneCell.x ? "entry" : "tune"
                                panel.beginSongbookEdit(book.index, field)
                            }

                            TableTextCell {
                                Layout.fillWidth: true
                                text: book.name
                                open: panel.editingSongbook === book.index && panel.editingField === "name"
                                escapeKeeps: true
                                tabMoves: true
                                ink: Style.textBright
                                bold: true
                                onCommitted: function (text) {
                                    panel.endSongbookEdit(book.index, "name", text)
                                }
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
                                onCommitted: function (text) {
                                    panel.endSongbookEdit(book.index, "entry", text)
                                }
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
                                onCommitted: function (text) {
                                    panel.endSongbookEdit(book.index, "tune", text)
                                }
                                onTabbed: function (text, backward) {
                                    panel.tabSongbook(book.index, "tune", text, backward)
                                }
                            }
                        }
                    }
                }
            }
        }
        Column {
            id: forms
            width: panel.formsW
            // Puts the first box level with the well: the tabs over the well
            // are taller than a heading.
            topPadding: panel.sideBySide ? listHead.height - musicHead.height : 0

            GroupHeading {
                id: musicHead
                text: qsTr("Music")
            }
            GroupList {
                width: panel.formsW

                // The key the chords are written in. Blank, it shows the key
                // the chords suggest, which picking a key to play in fills in.
                // Text that names no key is kept, with a warning.
                SettingRow {
                    label: qsTr("Key")
                    hint: panel.dialog.keyView.readable || !panel.dialog.keyText.trim().length
                          ? "" : qsTr("Not a key")
                    hintInk: Style.textWarning
                    DialogField {
                        objectName: "keyField"
                        implicitWidth: Style.fieldShortW
                        escapeClearsFocus: true
                        text: panel.dialog.keyText
                        placeholder: panel.dialog.keyView.suggestedLabel
                        onEdited: function (v) { panel.dialog.keyText = v }
                    }
                }
                SongPlayRows {
                    dialog: panel.dialog
                }
                SettingRow {
                    label: qsTr("Meter")
                    DialogField {
                        implicitWidth: panel.lineW
                        escapeClearsFocus: true
                        text: panel.dialog.meterText
                        placeholder: qsTr("8.7.8.7 D")
                        onEdited: function (v) { panel.dialog.meterText = v }
                    }
                }
            }

            GroupHeading {
                text: qsTr("Copyright")
            }
            GroupList {
                width: panel.formsW

                SettingRow {
                    label: qsTr("Copyright")
                    DialogField {
                        implicitWidth: panel.lineW
                        escapeClearsFocus: true
                        text: panel.dialog.copyrightText
                        placeholder: qsTr("Public domain")
                        onEdited: function (v) { panel.dialog.copyrightText = v }
                    }
                }
                SettingRow {
                    label: qsTr("CCLI number")
                    DialogField {
                        implicitWidth: Style.fieldShortW
                        escapeClearsFocus: true
                        text: panel.dialog.ccliSongNumber
                        placeholder: qsTr("7201044")
                        onEdited: function (v) { panel.dialog.ccliSongNumber = v }
                    }
                }
                SettingRow {
                    label: qsTr("Show on screen via token")
                    ToggleSwitch {
                        checked: panel.dialog.showCopyright
                        onToggled: panel.dialog.showCopyright = !panel.dialog.showCopyright
                    }
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Topics")
    }
    TagField {
        id: topicField
        width: panel.columnWidth
        roomy: true
        // Room for more lines of topics, before it grows.
        height: Math.max(80, implicitHeight)
        tags: panel.dialog.topics
        placeholder: qsTr("Add a topic…")
        onAdded: function (text) { panel.dialog.addTopic(text) }
        onRemoved: function (index) { panel.dialog.removeTopic(index) }
    }
}
