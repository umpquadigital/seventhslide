import QtQuick
import SeventhSlide

// Timers page of Service Settings: the service's own timers. They are
// ServiceTimersState's drafts, kept on Save.
TimerTable {
    id: page

    required property ServiceTimersState dialog

    timers: page.dialog.timers
    rows: page.dialog.draft
    ofService: true
    blurb: qsTr("Timers for this service only, such as each segment’s length. A clock on an output or "
                + "a slide shows one by its name.")
    onAdded: function (fields) { page.dialog.add(fields) }
    onChanged: function (fields) { page.dialog.put(fields) }
    onRemoved: function (uid) { page.dialog.remove(uid) }
    onMoved: function (uid, step) { page.dialog.move(uid, step) }
}
