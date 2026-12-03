import QtQuick
import SeventhSlide
import "../js/DateText.js" as DateText

// Service Settings' General page as it stands: the service's title, date,
// time and tags as typed, against what they were when the window opened.
// Service Settings' Save keeps only what changed (change()).
QtObject {
    id: state

    /// The service as it was opened ({name, date, time, timeLabel, tags}:
    /// LibraryController.serviceDetails).
    property var saved: ({})
    property string draftName: ""
    /// The date's day, month and year as typed in their three fields:
    /// "03", "4", "2026", "26"...; all "" for no date.
    property string draftDay: ""
    property string draftMonth: ""
    property string draftYear: ""
    /// The date typed, as ``yyyy-MM-dd``: "" for none, null for what is not
    /// a date (a field left empty, February 30).
    readonly property var draftDate: DateText.dateOf(state.draftDay, state.draftMonth, state.draftYear)
    /// Whether any of the date's fields has something in it.
    readonly property bool dateTyped: (state.draftDay + state.draftMonth + state.draftYear).trim().length > 0
    /// The order of the date's fields, "MDY", "DMY" or "YMD", and what shows
    /// between them: the app's locale's short date (en_US: MM / DD / YYYY).
    readonly property string dateOrder: DateText.orderOf(Qt.locale().dateFormat(Locale.ShortFormat))
    readonly property string dateSeparator: DateText.separatorOf(Qt.locale().dateFormat(Locale.ShortFormat))
    /// The time as typed: "7:30 PM", "1930"...
    property string draftTimeText: ""
    property var draftTags: []

    /// Start again from ``details`` (serviceDetails).
    function load(details) {
        state.saved = details
        state.draftName = details.name
        const day = DateText.partsOf(details.date)
        state.draftYear = day.Y
        state.draftMonth = day.M
        state.draftDay = day.D
        state.draftTimeText = details.timeLabel
        state.draftTags = details.tags
    }

    /// Whether anything differs from what was opened.
    function hasChanges() {
        return state.draftName.trim() !== state.saved.name
            || state.draftDate !== state.saved.date
            || state.draftTimeText !== state.saved.timeLabel
            || JSON.stringify(state.draftTags) !== JSON.stringify(state.saved.tags)
    }

    /// A time's example, as the locale writes one.
    function timeExample(h, min) { return DateText.timeExample(h, min, Qt.locale()) }

    function setDatePart(part, text) {
        if (part === "D")
            state.draftDay = text
        else if (part === "M")
            state.draftMonth = text
        else
            state.draftYear = text
    }

    /// When the service is held, as updateService takes its ``at``: "" for
    /// no date, midnight for a date with no time.
    function scheduleIso(date, time) {
        return date.length ? date + "T" + (time.length ? time : "00:00") + ":00" : ""
    }

    /// Add tag ``text``, tidied, unless the service has it in any case.
    function addTag(text) {
        const tag = String(text || "").trim().replace(/\s+/g, " ")
        if (!tag.length)
            return
        const lower = tag.toLowerCase()
        if (state.draftTags.some(function (t) { return String(t).toLowerCase() === lower }))
            return
        state.draftTags = state.draftTags.concat([tag])
    }

    function removeTag(index) {
        if (index < 0 || index >= state.draftTags.length)
            return
        const next = state.draftTags.slice()
        next.splice(index, 1)
        state.draftTags = next
    }

    /// What changed, as ``library.updateService`` takes it: only the fields
    /// that differ from those opened. ``{error}`` instead when a date or time
    /// typed is not one, so nothing is kept.
    function change() {
        if (state.draftDate === null) {
            const parts = [state.draftDay, state.draftMonth, state.draftYear]
            if (parts.some(function (p) { return !String(p).trim().length }))
                return { error: qsTr("Type the service’s day, month and year, or leave all three empty.") }
            return { error: qsTr("“%1” is not a date.").arg(DateText.typedDate(state.draftDay, state.draftMonth,
                                                                              state.draftYear, state.dateOrder,
                                                                              state.dateSeparator)) }
        }
        // The time as it opened is the locale's label of the stored one, which
        // the parser need not read ("오전 11:00"): left as it was, it is that.
        const time = state.draftTimeText === state.saved.timeLabel ? (state.saved.time || "")
                                                                   : DateText.parseTime(state.draftTimeText, Qt.locale())
        if (state.draftDate.length && time === null)
            return { error: qsTr("“%1” is not a time. Try %2.").arg(state.draftTimeText.trim())
                                                               .arg(DateText.timeExample(19, 0, Qt.locale())) }
        const out = {}
        if (state.draftName.trim() !== state.saved.name)
            out.name = state.draftName
        const iso = state.scheduleIso(state.draftDate, time || "")
        if (iso !== state.scheduleIso(state.saved.date, state.saved.time))
            out.at = iso
        if (JSON.stringify(state.draftTags) !== JSON.stringify(state.saved.tags))
            out.tags = state.draftTags
        return out
    }
}
