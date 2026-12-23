pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The timers of the library or of a service, as Settings' and Service
// Settings' Timers pages list them, laid out as Stacks is: a dark well
// holding a table, Order, Name, Counts and Time, and over it arrows that
// move the picked timer up and down, then Delete and New. A double click
// on a name edits it in place; the rest is set in its cell. It changes nothing
// itself: each change is asked for with a signal, and the page puts it in
// ``rows``. Clocks find a timer by its name, so a rename or a delete that
// would leave one with nothing to show asks first.
Item {
    id: table

    required property TimersController timers
    /// Each timer's settings (timer_fields.hpp), in order. Every one has a
    /// uid of its own here.
    property var rows: []
    /// They are a service's, not the library's.
    property bool ofService: false
    /// Delete asks whatever it takes: there is no Cancel after it.
    property bool deleteAsks: false
    property string blurb: ""

    /// Something typed that will not do, or "" to clear the last.
    signal reported(string error)
    signal added(var fields)
    signal changed(var fields)
    signal removed(string uid)
    /// Move timer ``uid`` ``step`` rows (-1 up, 1 down).
    signal moved(string uid, int step)
    /// ``act`` is to run once the operator agrees to ``question``, about a
    /// delete or a rename.
    signal confirmWanted(bool deleting, string question, var act)

    /// The timer picked, and the one whose name is open for editing, or "".
    property string pickedUid: ""
    property string editingUid: ""
    readonly property int shownIndex: {
        if (!table.rows.length)
            return -1
        return Math.max(0, table.indexOf(table.pickedUid))
    }

    /// The columns but Order and Name, header and rows alike.
    readonly property int kindW: 112
    readonly property int timeW: 90

    function indexOf(uid) {
        return table.rows.findIndex(function (t) { return t.uid === uid })
    }
    function pick(uid) {
        table.pickedUid = uid
    }

    /// A new timer, last, its name open to be typed over.
    function add() {
        const fields = table.timers.newFields()
        const names = table.rows.map(function (t) { return t.name })
        fields.name = qsTr("Timer")
        for (let n = 2; table.timers.nameRefusal(fields.name, names).length; ++n)
            fields.name = qsTr("Timer %1").arg(n)
        const before = table.rows.length
        table.reported("")
        table.added(fields)
        if (table.rows.length <= before)
            return
        const uid = table.rows[table.rows.length - 1].uid
        table.pick(uid)
        list.positionViewAtEnd()
        table.editingUid = uid
    }

    /// ``fields`` with ``more`` in place of its own.
    function change(fields, more) {
        table.reported("")
        table.changed(Object.assign({}, fields, more))
    }

    /// Close the name open, keeping ``text`` when ``keep``.
    function endEdit(keep, text) {
        const at = table.indexOf(table.editingUid)
        table.editingUid = ""
        const name = text.trim()
        if (!keep || at < 0 || !name.length || name === table.rows[at].name)
            return
        const fields = table.rows[at]
        const others = table.rows.filter(function (t) { return t.uid !== fields.uid })
                                 .map(function (t) { return t.name })
        const why = table.timers.nameRefusal(name, others)
        if (why.length) {
            table.reported(why)
            return
        }
        const note = table.timers.sameName(name, fields.name)
                   ? "" : table.timers.clocksNote(fields.name, table.ofService)
        if (!note.length) {
            table.change(fields, { name: name })
            return
        }
        table.confirmWanted(false, qsTr("Rename “%1” to “%2”?").arg(fields.name).arg(name) + "\n\n" + note,
                            function () { table.change(fields, { name: name }) })
    }

    function askDelete() {
        const fields = table.rows[table.shownIndex]
        const note = table.timers.clocksNote(fields.name, table.ofService)
        const remove = function () {
            table.reported("")
            table.removed(fields.uid)
        }
        if (note.length || table.deleteAsks)
            table.confirmWanted(true, qsTr("Delete “%1”?").arg(fields.name)
                                      + (note.length ? "\n\n" + note : ""), remove)
        else
            remove()
    }

    /// Move the timer picked ``step`` rows, keeping it in view.
    function moveShown(step) {
        const uid = table.rows[table.shownIndex].uid
        table.pick(uid)
        table.moved(uid, step)
        list.positionViewAtIndex(table.indexOf(uid), ListView.Contain)
    }

    /// ``typed`` in seconds; -1 for what is not a length of time, 0 for none.
    function seconds(typed) {
        return typed.trim().length ? table.timers.parseLength(typed) : 0
    }
    /// ``typed`` in seconds from midnight; -1 for what is not a time.
    function timeOfDay(typed) {
        const time = DateText.parseTime(typed)
        if (!time)
            return -1
        const parts = time.split(":")
        return Number(parts[0]) * 3600 + Number(parts[1]) * 60
    }
    /// What a timer counts, as its Time cell shows it.
    function timeText(fields) {
        if (fields.kind === "countdown")
            return table.timers.lengthText(fields.lengthS)
        if (fields.kind === "elapsed")
            return fields.limitS > 0 ? table.timers.lengthText(fields.limitS) : ""
        const two = function (n) { return String(n).padStart(2, "0") }
        return DateText.timeText(two(Math.floor(fields.timeOfDayS / 3600)) + ":"
                                 + two(Math.floor(fields.timeOfDayS / 60) % 60))
    }
    function setTime(fields, typed) {
        if (typed === table.timeText(fields))
            return
        if (fields.kind === "countdown_to") {
            const at = table.timeOfDay(typed)
            if (at < 0)
                table.reported(qsTr("Type a time of day, like %1.").arg(DateText.timeExample(11, 0)))
            else
                table.change(fields, { timeOfDayS: at })
            return
        }
        const length = table.seconds(typed)
        if (length < 0 || (length === 0 && fields.kind === "countdown"))
            table.reported(table.lengthHelp())
        else
            table.change(fields, fields.kind === "countdown" ? { lengthS: length } : { limitS: length })
    }
    function lengthHelp() {
        return qsTr("Type a time as minutes (30), minutes and seconds (4:05) or hours, minutes and "
                    + "seconds (1:30:00).")
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 14

        PageHeader {
            Layout.fillWidth: true
            title: qsTr("Timers")
            text: table.blurb
        }

        // They take the keys, so what is being typed is the timer's it was
        // typed for before they work on any.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            AppButton {
                objectName: "timerMoveUp"
                hint: qsTr("Move up")
                size: "control"
                takesFocus: true
                iconSource: Icons.url("up", ink)
                enabled: table.shownIndex > 0
                onClicked: table.moveShown(-1)
            }
            AppButton {
                objectName: "timerMoveDown"
                hint: qsTr("Move down")
                size: "control"
                takesFocus: true
                iconSource: Icons.url("down", ink)
                enabled: table.shownIndex >= 0 && table.shownIndex < table.rows.length - 1
                onClicked: table.moveShown(1)
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "timerDelete"
                hint: qsTr("Delete")
                size: "control"
                takesFocus: true
                iconSource: Icons.url("trash", ink)
                enabled: table.shownIndex >= 0
                onClicked: table.askDelete()
            }
            AppButton {
                objectName: "timerNew"
                size: "control"
                takesFocus: true
                primary: true
                label: qsTr("New")
                iconSource: Icons.url("plus", ink)
                onClicked: table.add()
            }
        }

        ListWell {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: -4

            WellPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                showHeader: false

                TableHeaderBar {
                    rightInset: Style.scrollGutter(list)

                    TableColumnHead {
                        Layout.preferredWidth: Style.orderColumnW + list.leftMargin
                        label: qsTr("Order")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.fillWidth: true
                        label: qsTr("Name")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: table.kindW
                        label: qsTr("Counts")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: table.timeW + 6
                        label: qsTr("Time")
                    }
                }

                WellList {
                    id: list
                    // By number: a row keeps its fields, and the keys in one,
                    // while what they hold changes.
                    model: table.rows.length

                    EmptyListNote {
                        visible: table.rows.length === 0
                        width: list.width - list.rightMargin
                        title: qsTr("No timers yet")
                        hint: table.ofService ? qsTr("A clock can count down to the service’s start without one.")
                                              : ""
                    }

                    delegate: TableRow {
                        id: row
                        required property int index
                        readonly property var timer: table.rows[row.index] ?? table.timers.newFields()

                        objectName: "timerSettingsRow"
                        implicitHeight: Style.groupRowH
                        selected: table.shownIndex === row.index
                        onClicked: table.pick(row.timer.uid)
                        onDoubleClicked: function (x) {
                            if (x >= nameCell.x && x < nameCell.x + nameCell.width) {
                                table.pick(row.timer.uid)
                                table.editingUid = row.timer.uid
                            }
                        }

                        TableTextCell {
                            Layout.preferredWidth: Style.orderColumnW
                            text: qsTr("#%1").arg(row.index + 1)
                            ink: Style.textSoft
                            centered: true
                        }
                        TableGroove {}
                        TableTextCell {
                            id: nameCell
                            objectName: "timerName"
                            Layout.fillWidth: true
                            text: row.timer.name
                            open: table.editingUid.length > 0 && table.editingUid === row.timer.uid
                            ink: Style.textBright
                            bold: true
                            onCommitted: function (text) { table.endEdit(true, text) }
                            onCanceled: table.endEdit(false, "")
                        }
                        TableGroove {}
                        Item {
                            Layout.preferredWidth: table.kindW
                            Layout.fillHeight: true
                            OptionField {
                                objectName: "timerKind"
                                accessibleName: qsTr("%1, counts").arg(row.rowLabel)
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                options: [
                                    { value: "countdown", label: qsTr("Down") },
                                    { value: "countdown_to", label: qsTr("To a time") },
                                    { value: "elapsed", label: qsTr("Up") }
                                ]
                                value: row.timer.kind
                                onPicked: function (v) {
                                    table.pick(row.timer.uid)
                                    table.change(row.timer, { kind: v })
                                }
                            }
                        }
                        TableGroove {}
                        Item {
                            Layout.preferredWidth: table.timeW
                            Layout.fillHeight: true
                            DialogField {
                                objectName: "timerLength"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                text: table.timeText(row.timer)
                                placeholder: row.timer.kind === "elapsed" ? qsTr("No limit") : ""
                                onInputFocusedChanged: if (inputFocused) table.pick(row.timer.uid)
                                onCommitted: function (v) { table.setTime(row.timer, v) }
                            }
                        }
                    }
                }
            }
        }
    }
}
