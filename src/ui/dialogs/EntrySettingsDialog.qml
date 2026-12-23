pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A schedule entry's settings (Item Settings), in a WindowShell over the main window: the
// stack it plays on, its speed, and when it starts and ends, as its program's
// clocks read them. What its speed means follows its content: a time for
// each step; a time, or Until it ends; To the end, or a time it loops for.
// It starts Now or at a date and time, and ends Forever or at one, each typed
// as Service Settings' date is (DateParts). A speed or a time that cannot be
// is said as it is typed; nothing is kept until Save.
ModalWindow {
    id: root
    z: Style.sheetZ + 1
    discardName: "entryDiscardConfirm"

    required property ShowConsole show
    readonly property ScheduleController schedule: root.show ? root.show.schedule : null

    property string errorText: ""
    property var entryId: -1
    /// What the entry had when the window opened.
    property var saved: ({})
    property string draftStack: ""
    /// Whole seconds as typed; "0" with ``draftUntilEnd``.
    property string draftSeconds: ""
    /// Until it ends, or To the end: no time.
    property bool draftUntilEnd: false

    readonly property string pace: String(root.saved.pace || "")
    /// The speed as it would be kept, in milliseconds; -1 for what is not a
    /// number.
    readonly property real draftSpeedMs: {
        if (root.pace !== "steps" && root.draftUntilEnd)
            return 0
        const text = root.draftSeconds.trim()
        return /^\d+$/.test(text) ? Number(text) * 1000 : -1
    }
    /// What would be kept: a failure to keep it is said until it changes.
    readonly property string draftKey: [root.draftStack, root.draftSpeedMs, root.starts.at,
                                        root.ends.at].join("|")
    onDraftKeyChanged: root.errorText = ""
    /// Why what is typed cannot be kept, as it is typed; empty when it can.
    readonly property string refusal: {
        if (!root.open || !root.schedule)
            return ""
        if (root.draftSpeedMs < 0)
            return qsTr("A time is a whole number of seconds.")
        const speed = root.schedule.speedRefusal(String(root.saved.itemType), root.draftSpeedMs)
        if (speed.length)
            return speed
        return root.starts.refusal || root.ends.refusal
            || root.schedule.timesRefusal(root.starts.at || "", root.ends.at || "")
    }

    /// The window closed, saved or not.
    signal closed()

    // Another show shown: its entry is not this one's to set.
    onShowChanged: root.close()

    /// Today in the program's time zone, as DateText.partsOf gives it.
    function today() {
        return DateText.partsOf(root.schedule ? root.schedule.today() : "")
    }

    /// When it starts or ends: not ``set``, Now or Forever; else at the day,
    /// month, year and time as typed.
    component When: QtObject {
        id: when
        /// Its time field's example, and what a time just chosen starts as.
        required property string example
        /// What a day or a time left out is refused with.
        required property string noDay
        required property string noTime
        property bool set: false
        property string day: ""
        property string month: ""
        property string year: ""
        property string time: ""
        readonly property var _date: DateText.dateOf(when.day, when.month, when.year)
        readonly property var _time: DateText.parseTime(when.time)
        /// As the entry keeps it (``yyyy-MM-ddTHH:mm:ss``): "" for not set,
        /// null for what is not a date and time.
        readonly property var at: !when.set ? ""
                                  : when._date && when._time ? when._date + "T" + when._time + ":00" : null
        /// Why what is typed is not a date and time; empty when it is.
        readonly property string refusal: {
            if (!when.set)
                return ""
            if (when._date === "")
                return when.noDay
            if (when._date === null)
                return qsTr("“%1” is not a date.").arg(DateText.typedDate(
                            when.day, when.month, when.year, DateText.dateOrder, DateText.dateSeparator))
            if (when._time === "")
                return when.noTime
            if (when._time === null)
                return qsTr("“%1” is not a time. Try %2.").arg(when.time.trim()).arg(when.example)
            return ""
        }

        /// ``at`` as kept: "" for Now or Forever.
        function load(at) {
            const kept = String(at || "")
            when.set = kept.length > 0
            when._fill(DateText.partsOf(kept.slice(0, 10)), DateText.timeText(kept.slice(11, 16)))
        }
        /// At a time (``on``), not Now or Forever: ``today`` (as DateText.partsOf
        /// gives it) at the example's time, until something else is typed.
        function choose(on, today) {
            when.set = on
            if (on && !when.year.length)
                when._fill(today, when.example)
        }
        function _fill(parts, time) {
            when.day = parts.D
            when.month = parts.M
            when.year = parts.Y
            when.time = time
        }
        /// Part ``part`` ("D", "M" or "Y") of the day is now ``text``.
        function setPart(part, text) {
            if (part === "D")
                when.day = text
            else if (part === "M")
                when.month = text
            else
                when.year = text
        }
    }
    readonly property When starts: When {
        example: DateText.timeExample(9, 0)
        noDay: qsTr("Say what day it starts.")
        noTime: qsTr("Say what time it starts, such as %1.").arg(example)
    }
    readonly property When ends: When {
        example: DateText.timeExample(17, 0)
        noDay: qsTr("Say what day it ends.")
        noTime: qsTr("Say what time it ends, such as %1.").arg(example)
    }

    /// Entry ``which``'s settings.
    function openFor(which) {
        if (!root.schedule)
            return
        const entry = root.schedule.entry(which)
        if (entry.itemType === undefined)
            return
        root.entryId = which
        root.saved = entry
        root.draftStack = String(entry.stackId)
        root.draftUntilEnd = entry.pace !== "steps" && Number(entry.speedMs) === 0
        root.draftSeconds = root.draftUntilEnd
                            ? String(entry.pace === "media" ? 30 : 10)
                            : String(Math.round(Number(entry.speedMs) / 1000))
        root.starts.load(entry.startsAt)
        root.ends.load(entry.endsAt)
        root.errorText = ""
        root.open = true
        root.forceActiveFocus()
    }

    function close() {
        const was = root.open
        root.open = false
        root.errorText = ""
        root.entryId = -1
        if (was)
            root.closed()
    }

    function hasChanges() {
        return root.open && (root.draftStack !== String(root.saved.stackId)
                             || root.draftSpeedMs !== Number(root.saved.speedMs)
                             || root.starts.at !== String(root.saved.startsAt)
                             || root.ends.at !== String(root.saved.endsAt))
    }

    function save() {
        // What cannot be kept is said already, as it is typed.
        if (!root.schedule || root.entryId < 0 || root.refusal.length)
            return
        const err = root.schedule.setEntry(root.entryId, root.draftStack, root.draftSpeedMs,
                                           root.starts.at, root.ends.at)
        if (err.length) {
            root.errorText = err
            return
        }
        root.close()
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Item Settings")
        errorText: root.errorText.length ? root.errorText : root.refusal
        acceptEnabled: root.refusal.length === 0
        onCanceled: root.cancel()
        onAccepted: root.save()

        ScrollPage {
            id: page
            anchors.fill: parent

            PageHeader {
                width: page.columnWidth
                title: String(root.saved.title || "")
                text: qsTr("When this item plays, on which stack, and for how long. Times are "
                           + "in the program’s time zone, %1.")
                          .arg(root.schedule ? root.schedule.timeZone.replace(/_/g, " ") : "")
            }

            GroupHeading {
                text: qsTr("Playing")
            }
            GroupList {
                width: page.columnWidth

                SettingRow {
                    label: qsTr("Stack")
                    OptionField {
                        objectName: "entryStackField"
                        implicitWidth: Style.fieldLongW
                        options: root.show ? root.show.stacks.all.map(s => ({
                            value: String(s.id), label: String(s.name)
                        })) : []
                        value: root.draftStack
                        onPicked: function (value) { root.draftStack = String(value) }
                    }
                }
                SettingRow {
                    visible: root.pace !== "steps"
                    label: root.pace === "media" ? qsTr("Plays") : qsTr("Shows")
                    SegmentedControl {
                        objectName: "entryLengthChoice"
                        options: root.pace === "media" ? [qsTr("To the end"), qsTr("For a time")]
                                                       : [qsTr("For a time"), qsTr("Until it ends")]
                        current: root.pace === "media" ? (root.draftUntilEnd ? 0 : 1)
                                                       : (root.draftUntilEnd ? 1 : 0)
                        onChosen: function (index) {
                            root.draftUntilEnd = root.pace === "media" ? index === 0 : index === 1
                        }
                    }
                }
                SettingRow {
                    visible: root.pace === "steps" || !root.draftUntilEnd
                    label: root.pace === "steps" ? qsTr("Each step")
                                                 : root.pace === "media" ? qsTr("Loops for")
                                                                         : qsTr("For")
                    Row {
                        spacing: 8
                        DialogField {
                            objectName: "entrySecondsField"
                            implicitWidth: Style.fieldShortW
                            text: root.draftSeconds
                            horizontalAlignment: TextInput.AlignRight
                            inputMethodHints: Qt.ImhDigitsOnly
                            onEdited: function (v) { root.draftSeconds = v }
                            onSubmitted: root.save()
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("seconds")
                            color: Style.textCaption
                            font.pixelSize: Style.fontUi
                        }
                    }
                }
            }

            GroupHeading {
                text: qsTr("When")
            }
            GroupList {
                width: page.columnWidth

                SettingRow {
                    label: qsTr("Starts")
                    SegmentedControl {
                        objectName: "entryStartsChoice"
                        options: [qsTr("Now"), qsTr("At a time")]
                        current: root.starts.set ? 1 : 0
                        onChosen: function (index) { root.starts.choose(index === 1, root.today()) }
                    }
                }
                SettingRow {
                    visible: root.starts.set
                    label: qsTr("On")
                    DateParts {
                        namePrefix: "entryStarts"
                        day: root.starts.day
                        month: root.starts.month
                        year: root.starts.year
                        onPartEdited: function (part, text) { root.starts.setPart(part, text) }
                    }
                }
                SettingRow {
                    visible: root.starts.set
                    label: qsTr("At")
                    DialogField {
                        objectName: "entryStartsTime"
                        implicitWidth: Style.fieldShortW
                        text: root.starts.time
                        placeholder: root.starts.example
                        onEdited: function (v) { root.starts.time = v }
                        onSubmitted: root.save()
                    }
                }
                SettingRow {
                    label: qsTr("Ends")
                    SegmentedControl {
                        objectName: "entryEndsChoice"
                        options: [qsTr("Forever"), qsTr("At a time")]
                        current: root.ends.set ? 1 : 0
                        onChosen: function (index) { root.ends.choose(index === 1, root.today()) }
                    }
                }
                SettingRow {
                    visible: root.ends.set
                    label: qsTr("On")
                    DateParts {
                        namePrefix: "entryEnds"
                        day: root.ends.day
                        month: root.ends.month
                        year: root.ends.year
                        onPartEdited: function (part, text) { root.ends.setPart(part, text) }
                    }
                }
                SettingRow {
                    visible: root.ends.set
                    label: qsTr("At")
                    DialogField {
                        objectName: "entryEndsTime"
                        implicitWidth: Style.fieldShortW
                        text: root.ends.time
                        placeholder: root.ends.example
                        onEdited: function (v) { root.ends.time = v }
                        onSubmitted: root.save()
                    }
                }
            }
        }
    }
}
