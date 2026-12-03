pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import SeventhSlide
import "../js/DateText.js" as DateText

// A schedule entry's settings (Item Settings), in a WindowShell over the main window: the
// stack it plays on, its speed, and when it starts and ends, as its program's
// clocks read them. What its speed means follows its content: a time for
// each step; a time, or Until it ends; To the end, or a time it loops for.
// It starts Now or at a date and time, and ends Forever or at one, each typed
// as Service Settings' date is (DateParts). A speed or a time that cannot be
// is said as it is typed; nothing is kept until Save.
Item {
    id: root
    visible: open
    z: Style.sheetZ + 1
    focus: open

    required property ShowConsole show
    readonly property ScheduleController schedule: root.show ? root.show.schedule : null

    property bool open: false
    property string errorText: ""
    property var entryId: -1
    /// What the entry had when the window opened.
    property var saved: ({})
    property string draftStack: ""
    /// Whole seconds as typed; "0" with ``draftUntilEnd``.
    property string draftSeconds: ""
    /// Until it ends, or To the end: no time.
    property bool draftUntilEnd: false
    /// It starts at a time typed below, not Now; its day, month, year and
    /// time as typed.
    property bool startsSet: false
    property string startsDay: ""
    property string startsMonth: ""
    property string startsYear: ""
    property string startsTime: ""
    /// It ends at a time typed below, not Forever.
    property bool endsSet: false
    property string endsDay: ""
    property string endsMonth: ""
    property string endsYear: ""
    property string endsTime: ""

    readonly property string pace: String(root.saved.pace || "")
    /// The speed as it would be kept, in milliseconds; -1 for what is not a
    /// number.
    readonly property real draftSpeedMs: {
        if (root.pace !== "steps" && root.draftUntilEnd)
            return 0
        const text = root.draftSeconds.trim()
        return /^\d+$/.test(text) ? Number(text) * 1000 : -1
    }
    /// The start and end as the entry keeps them: "" for Now and Forever,
    /// null for what is not a date and time.
    readonly property var draftStartsAt: root.startsSet
                                         ? root.timeOf(root.startsDay, root.startsMonth,
                                                       root.startsYear, root.startsTime)
                                         : ""
    readonly property var draftEndsAt: root.endsSet
                                       ? root.timeOf(root.endsDay, root.endsMonth, root.endsYear,
                                                     root.endsTime)
                                       : ""
    /// What would be kept: a failure to keep it is said until it changes.
    readonly property string draftKey: [root.draftStack, root.draftSpeedMs, root.draftStartsAt,
                                        root.draftEndsAt].join("|")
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
        if (root.startsSet) {
            const why = root.whenRefusal(root.startsDay, root.startsMonth, root.startsYear,
                                         root.startsTime, true)
            if (why.length)
                return why
        }
        if (root.endsSet) {
            const why = root.whenRefusal(root.endsDay, root.endsMonth, root.endsYear,
                                         root.endsTime, false)
            if (why.length)
                return why
        }
        return root.schedule.timesRefusal(root.draftStartsAt || "", root.draftEndsAt || "")
    }

    /// The window closed, saved or not.
    signal closed()

    // Another show shown: its entry is not this one's to set.
    onShowChanged: root.close()

    /// ``day``, ``month``, ``year`` and ``time`` as typed, as the entry keeps
    /// a time (``yyyy-MM-ddTHH:mm:ss``); null for what is not a date and time.
    function timeOf(day, month, year, time) {
        const date = DateText.dateOf(day, month, year)
        const at = DateText.parseTime(time, Qt.locale())
        return date && at ? date + "T" + at + ":00" : null
    }

    /// Why ``day``, ``month``, ``year`` and ``time`` are not when it
    /// ``starts`` (or ends); empty when they are.
    function whenRefusal(day, month, year, time, starts) {
        const order = DateText.orderOf(Qt.locale().dateFormat(Locale.ShortFormat))
        const separator = DateText.separatorOf(Qt.locale().dateFormat(Locale.ShortFormat))
        const date = DateText.dateOf(day, month, year)
        if (date === "")
            return starts ? qsTr("Say what day it starts.") : qsTr("Say what day it ends.")
        if (date === null)
            return qsTr("“%1” is not a date.").arg(DateText.typedDate(day, month, year, order,
                                                                      separator))
        const at = DateText.parseTime(time, Qt.locale())
        if (at === "")
            return starts ? qsTr("Say what time it starts, such as %1.").arg(root.example(true))
                          : qsTr("Say what time it ends, such as %1.").arg(root.example(false))
        if (at === null)
            return qsTr("“%1” is not a time. Try %2.").arg(time.trim()).arg(root.example(starts))
        return ""
    }

    /// A time for a field's example: nine in the morning for a start, five
    /// in the afternoon for an end, as this computer writes them.
    function example(starts) {
        return DateText.timeExample(starts ? 9 : 17, 0, Qt.locale())
    }

    /// Set when it starts (``starts``) or ends to ``at`` as kept: "" for Now
    /// or Forever.
    function loadWhen(at, starts) {
        const kept = String(at || "")
        const parts = DateText.partsOf(kept.slice(0, 10))
        const time = DateText.timeText(kept.slice(11, 16), Qt.locale())
        if (starts) {
            root.startsSet = kept.length > 0
            root.startsDay = parts.D
            root.startsMonth = parts.M
            root.startsYear = parts.Y
            root.startsTime = time
        } else {
            root.endsSet = kept.length > 0
            root.endsDay = parts.D
            root.endsMonth = parts.M
            root.endsYear = parts.Y
            root.endsTime = time
        }
    }

    /// It starts (``starts``) or ends at a time, not Now or Forever: today in
    /// the program's time zone, at the example's time, until something else
    /// is typed.
    function setWhen(starts, on) {
        const today = DateText.partsOf(root.schedule ? root.schedule.today() : "")
        if (starts) {
            root.startsSet = on
            if (on && !root.startsYear.length) {
                root.startsDay = today.D
                root.startsMonth = today.M
                root.startsYear = today.Y
                root.startsTime = root.example(true)
            }
        } else {
            root.endsSet = on
            if (on && !root.endsYear.length) {
                root.endsDay = today.D
                root.endsMonth = today.M
                root.endsYear = today.Y
                root.endsTime = root.example(false)
            }
        }
    }

    /// Part ``part`` ("D", "M" or "Y") of when it starts (``starts``) or ends
    /// is now ``text``.
    function setPart(starts, part, text) {
        if (starts && part === "D")
            root.startsDay = text
        else if (starts && part === "M")
            root.startsMonth = text
        else if (starts)
            root.startsYear = text
        else if (part === "D")
            root.endsDay = text
        else if (part === "M")
            root.endsMonth = text
        else
            root.endsYear = text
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
        root.loadWhen(entry.startsAt, true)
        root.loadWhen(entry.endsAt, false)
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
                             || root.draftStartsAt !== String(root.saved.startsAt)
                             || root.draftEndsAt !== String(root.saved.endsAt))
    }

    function requestCancel() {
        if (root.hasChanges())
            discardConfirm.open = true
        else
            root.close()
    }

    function save() {
        // What cannot be kept is said already, as it is typed.
        if (!root.schedule || root.entryId < 0 || root.refusal.length)
            return
        const err = root.schedule.setEntry(root.entryId, root.draftStack, root.draftSpeedMs,
                                           root.draftStartsAt, root.draftEndsAt)
        if (err.length) {
            root.errorText = err
            return
        }
        root.close()
    }

    parent: Window.window ? Window.window.contentItem : parent
    width: visible && parent ? parent.width : 0
    height: visible && parent ? parent.height : 0

    ModalScrim {
        anchors.fill: parent
        tint: Style.sheetScrim
        onClicked: root.requestCancel()
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Item Settings")
        errorText: root.errorText.length ? root.errorText : root.refusal
        acceptEnabled: root.refusal.length === 0
        onCanceled: root.requestCancel()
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
                        current: root.startsSet ? 1 : 0
                        onChosen: function (index) { root.setWhen(true, index === 1) }
                    }
                }
                SettingRow {
                    visible: root.startsSet
                    label: qsTr("On")
                    DateParts {
                        namePrefix: "entryStarts"
                        day: root.startsDay
                        month: root.startsMonth
                        year: root.startsYear
                        onPartEdited: function (part, text) { root.setPart(true, part, text) }
                    }
                }
                SettingRow {
                    visible: root.startsSet
                    label: qsTr("At")
                    DialogField {
                        objectName: "entryStartsTime"
                        implicitWidth: Style.fieldShortW
                        text: root.startsTime
                        placeholder: root.example(true)
                        onEdited: function (v) { root.startsTime = v }
                        onSubmitted: root.save()
                    }
                }
                SettingRow {
                    label: qsTr("Ends")
                    SegmentedControl {
                        objectName: "entryEndsChoice"
                        options: [qsTr("Forever"), qsTr("At a time")]
                        current: root.endsSet ? 1 : 0
                        onChosen: function (index) { root.setWhen(false, index === 1) }
                    }
                }
                SettingRow {
                    visible: root.endsSet
                    label: qsTr("On")
                    DateParts {
                        namePrefix: "entryEnds"
                        day: root.endsDay
                        month: root.endsMonth
                        year: root.endsYear
                        onPartEdited: function (part, text) { root.setPart(false, part, text) }
                    }
                }
                SettingRow {
                    visible: root.endsSet
                    label: qsTr("At")
                    DialogField {
                        objectName: "entryEndsTime"
                        implicitWidth: Style.fieldShortW
                        text: root.endsTime
                        placeholder: root.example(false)
                        onEdited: function (v) { root.endsTime = v }
                        onSubmitted: root.save()
                    }
                }
            }
        }
    }

    DiscardConfirm {
        id: discardConfirm
        objectName: "entryDiscardConfirm"
        onOpenChanged: if (!open && root.open) root.forceActiveFocus()
        blurb: qsTr("Closing the window now loses what you have not saved.")
        onAccepted: root.close()
    }

    Keys.onEscapePressed: function (event) {
        root.requestCancel()
        event.accepted = true
    }
}
