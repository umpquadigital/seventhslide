import QtQuick
import SeventhSlide

// Timers page of Settings: the library's own timers, for any service. Each
// change is kept as it is made.
TimerTable {
    id: panel

    required property SessionFacade session

    timers: panel.session.timers
    rows: panel.timers.globalFields
    deleteAsks: true
    blurb: qsTr("Timers for any service, or for use without one. A clock on an output or a slide shows "
                + "one by its name. A service’s own timers are in Service Settings.")
    onAdded: function (fields) { panel.reported(panel.timers.keepTimer(fields)) }
    onChanged: function (fields) { panel.reported(panel.timers.keepTimer(fields)) }
    onRemoved: function (uid) { panel.reported(panel.timers.deleteTimer(uid)) }
    onMoved: function (uid, step) { panel.reported(panel.timers.moveTimer(uid, step)) }
}
