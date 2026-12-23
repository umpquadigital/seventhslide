import QtQuick
import SeventhSlide

// Timers page of Settings: the library's own timers, for any service. Each
// change is kept as it is made.
TimerTable {
    id: panel

    required property SessionFacade session

    function report(error) {
        panel.reported(error)
    }

    timers: panel.session.timers
    rows: panel.timers.globalFields
    deleteAsks: true
    blurb: qsTr("Timers for any service, or for use without one. A clock on an output or a slide shows "
                + "one by its name. A service’s own timers are in Service Settings.")
    onAdded: function (fields) { panel.report(panel.timers.keepTimer(fields)) }
    onChanged: function (fields) { panel.report(panel.timers.keepTimer(fields)) }
    onRemoved: function (uid) { panel.report(panel.timers.deleteTimer(uid)) }
    onMoved: function (uid, step) { panel.report(panel.timers.moveTimer(uid, step)) }
}
