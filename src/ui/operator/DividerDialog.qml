pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A divider, added or edited: its name, and how its section plays from the
// play button on its row.
AppDialog {
    id: root

    required property ShowConsole show
    /// The divider edited; -1 while one is added.
    property var itemId: -1
    property string name: ""
    property real advanceMs: 0
    /// What the section does at its end: an index into ``_endings``.
    property int ending: 0
    readonly property var _endings: [
        { label: qsTr("Stop"), loop: false, playNext: false },
        { label: qsTr("Loop"), loop: true, playNext: false },
        { label: qsTr("Play next section"), loop: false, playNext: true }
    ]

    readonly property bool adding: root.itemId < 0

    /// Why the add or the edit was refused. The card has closed by then, so
    /// the panel shows it.
    signal failed(string message)

    title: root.adding ? qsTr("Add divider") : qsTr("Edit divider")
    acceptLabel: root.adding ? qsTr("Add") : qsTr("Save")
    acceptEnabled: root.name.trim().length > 0
    cardWidth: Style.modalWideW

    /// Ask for a new divider, as a divider starts.
    function openToAdd() {
        if (root.show)
            root.load(-1, root.show.rundown.divider(-1))
    }

    /// Edit divider ``which``.
    function openToEdit(which) {
        if (!root.show)
            return
        const kept = root.show.rundown.divider(which)
        if (kept.title !== undefined)
            root.load(which, kept)
    }

    function load(which, kept) {
        root.itemId = which
        root.name = which < 0 ? qsTr("Section") : String(kept.title)
        root.advanceMs = Number(kept.advanceMs)
        root.ending = kept.loop ? 1 : kept.playNext ? 2 : 0
        root.open = true
    }

    onAccepted: {
        if (!root.show)
            return
        const ending = root._endings[root.ending]
        const section = { advanceMs: root.advanceMs, loop: ending.loop, playNext: ending.playNext }
        if (root.adding) {
            root.show.rundown.addDivider(root.name.trim(), -1, section)
            return
        }
        const err = root.show.rundown.setDivider(root.itemId, root.name.trim(), section)
        if (err.length)
            root.failed(err)
    }

    onOpenChanged: {
        if (root.open)
            Qt.callLater(root._takeFieldFocus)
    }
    /// After AppDialog's own grab, which runs in the same frame.
    function _takeFieldFocus() {
        if (!root.open)
            return
        nameField.focusInput()
        nameField.selectAll()
    }

    GroupList {
        Layout.fillWidth: true

        SettingRow {
            label: qsTr("Name")
            DialogField {
                id: nameField
                objectName: "dividerName"
                implicitWidth: Style.fieldLongW
                text: root.name
                onEdited: function (v) { root.name = v }
                onSubmitted: root.submit()
            }
        }
        SettingRow {
            label: qsTr("Each slide shows for")
            DurationField {
                objectName: "dividerAdvance"
                label: ""
                decimals: 0
                step: 1000
                minValue: 1000
                maxValue: 3600000
                live: true
                value: root.advanceMs
                onCommit: function (n) { root.advanceMs = n }
                onSubmitted: root.submit()
            }
        }
        SettingRow {
            label: qsTr("When it ends")
            SegmentedControl {
                objectName: "dividerEnding"
                options: root._endings.map(ending => ending.label)
                current: root.ending
                onChosen: function (index) { root.ending = index }
            }
        }
    }
}
