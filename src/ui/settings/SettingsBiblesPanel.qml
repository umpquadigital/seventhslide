pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Bibles page of Settings: one dark well holding a table of the translations,
// Name, Abbreviation and On, sorted by a click on a column's header. Over it,
// the search at the left and Delete and Import for the one picked at the
// right. A double click on a name or abbreviation edits it in place; a row's
// switch offers it for lookup or not (off, it stays imported). Its state and
// actions live on SettingsBiblesState; the file chooser and confirm are the
// dialog's.
Item {
    id: panel

    required property SettingsBiblesState dialog
    /// ``dialog.session``, typed, so calls on it are checked.
    readonly property SessionFacade session: panel.dialog.session
    readonly property bool searching: panel.dialog.bibleSearchText.trim().length > 0
    /// The translation picked, or null.
    readonly property var bible: panel.dialog.shownBible
    /// The cell open for editing: its translation (-1 for none) and column.
    property var editingId: -1
    property string editingField: ""
    /// The columns after Name, header and rows alike, padding and all.
    readonly property int abbreviationW: 116
    readonly property int onW: 56

    /// Open translation ``id``'s ``field`` ("name" or "abbreviation").
    function beginEdit(id, field) {
        panel.dialog.selectBible(id)
        panel.editingId = id
        panel.editingField = field
    }

    /// Close the cell open, keeping ``text`` when ``keep``.
    function endEdit(keep, text) {
        const id = panel.editingId
        const field = panel.editingField
        if (id === -1)
            return
        panel.editingId = -1
        panel.editingField = ""
        if (!keep)
            return
        // A moment later, as on Stacks: the list rebuilding its rows closes
        // an edit, and the change would rebuild them again mid-way.
        if (field === "name")
            Qt.callLater(panel.dialog.renameBible, id, text)
        else
            Qt.callLater(panel.dialog.setAbbreviation, id, text)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 14

        PageHeader {
            Layout.fillWidth: true
            title: qsTr("Bibles")
            text: qsTr("The Bible versions you can show on screen, imported from Zefania, "
                       + "OSIS or OpenSong files.")
        }

        // The search, and Delete and Import for the one picked, over the well.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            SearchField {
                Layout.preferredWidth: Style.fieldLongW
                placeholder: qsTr("Search Bibles")
                text: panel.dialog.bibleSearchText
                onEdited: function (v) { panel.dialog.bibleSearchText = v }
            }
            Item { Layout.fillWidth: true }
            AppButton {
                hint: qsTr("Delete")
                size: "control"
                icon: "trash"
                enabled: !!panel.bible
                onClicked: panel.dialog.beginDeleteBible(panel.bible.id)
            }
            AppButton {
                size: "control"
                primary: true
                label: panel.dialog.importing ? qsTr("Importing…") : qsTr("Import…")
                icon: "import"
                enabled: !!panel.session && panel.session.ready && !panel.dialog.importing
                onClicked: panel.dialog.openBibleImport()
            }
        }

        ListWell {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: -4

            WellPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                // The columns' names are the well's bar.
                showHeader: false

                // The columns' names; Name and Abbreviation sort.
                TableHeaderBar {
                    rightInset: Style.scrollGutter(bibleList)

                    TableColumnHead {
                        Layout.fillWidth: true
                        label: qsTr("Name")
                        sortable: true
                        sorted: panel.dialog.bibleSortKey === "name"
                        ascending: panel.dialog.bibleSortAsc
                        onClicked: panel.dialog.sortBiblesBy("name")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: panel.abbreviationW
                        label: qsTr("Abbreviation")
                        sortable: true
                        sorted: panel.dialog.bibleSortKey === "abbreviation"
                        ascending: panel.dialog.bibleSortAsc
                        onClicked: panel.dialog.sortBiblesBy("abbreviation")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: panel.onW + 6
                        label: qsTr("On")
                    }
                }

                WellList {
                    id: bibleList
                    model: panel.dialog.bibleRows
                    emptyTitle: panel.searching ? qsTr("No matches") : qsTr("No Bibles imported")
                    emptyHint: panel.searching
                               ? qsTr("Nothing found for “%1”.").arg(panel.dialog.bibleSearchText.trim())
                               : qsTr("Use Import to add a Zefania, OSIS or OpenSong XML file.")

                    delegate: TableRow {
                        id: bibleRow
                        required property var modelData
                        readonly property string name: bibleRow.modelData.name
                        readonly property string abbreviation: bibleRow.modelData.abbreviation
                        readonly property bool on: bibleRow.modelData.enabled
                        /// The cell being edited: "", "name" or "abbreviation".
                        readonly property string editing: panel.editingId === bibleRow.modelData.id
                                                          ? panel.editingField : ""
                        selected: !!panel.bible && bibleRow.modelData.id === panel.bible.id
                        onClicked: panel.dialog.selectBible(bibleRow.modelData.id)
                        onDoubleClicked: function (x) {
                            panel.beginEdit(bibleRow.modelData.id,
                                            x >= abbreviationCell.x ? "abbreviation" : "name")
                        }

                        TableTextCell {
                            Layout.fillWidth: true
                            text: bibleRow.name
                            open: bibleRow.editing === "name"
                            dim: !bibleRow.on
                            bold: bibleRow.selected
                            onCommitted: function (text) { panel.endEdit(true, text) }
                            onCanceled: panel.endEdit(false, "")
                        }
                        TableGroove {}
                        TableTextCell {
                            id: abbreviationCell
                            Layout.preferredWidth: panel.abbreviationW
                            text: bibleRow.abbreviation
                            open: bibleRow.editing === "abbreviation"
                            dim: !bibleRow.on
                            maxLength: 12
                            ink: Style.textSoft
                            onCommitted: function (text) { panel.endEdit(true, text) }
                            onCanceled: panel.endEdit(false, "")
                        }
                        TableGroove {}
                        Item {
                            Layout.preferredWidth: panel.onW
                            Layout.fillHeight: true
                            ToggleSwitch {
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                checked: bibleRow.on
                                onToggled: panel.dialog.setEnabled(bibleRow.modelData.id, !bibleRow.on)
                            }
                        }
                    }
                }
            }
        }
    }
}
