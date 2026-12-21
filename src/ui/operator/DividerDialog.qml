pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A divider, added or edited: its name, and how its section plays when it
// is played as a whole (the play button on its row): each slide shown for a
// time, videos and audio to their end, and round again with Loop.
AppDialog {
    id: root

    required property ShowConsole show
    /// The divider edited; -1 while one is added.
    property var itemId: -1
    property string name: ""
    property real advanceMs: 0
    property bool loop: false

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
        root.loop = !!kept.loop
        root.open = true
    }

    onAccepted: {
        if (!root.show)
            return
        const section = { advanceMs: root.advanceMs, loop: root.loop }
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

    FormRow {
        Layout.fillWidth: true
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

    Text {
        Layout.fillWidth: true
        Layout.topMargin: 6
        text: qsTr("When the section is played")
        color: Style.textMuted
        font.pixelSize: Style.fontSmall
        font.bold: true
    }

    FormRow {
        Layout.fillWidth: true
        label: qsTr("Each slide shows for")
        hint: qsTr("Videos and audio play to their end.")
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

    FormRow {
        Layout.fillWidth: true
        label: qsTr("Loop")
        hint: qsTr("Starts again after its last item.")
        ToggleSwitch {
            objectName: "dividerLoop"
            checked: root.loop
            onToggled: root.loop = !root.loop
        }
    }
}
