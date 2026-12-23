import QtQuick
import SeventhSlide
import "../js/Reorder.js" as Reorder

// The timers of the service Service Settings has open, as they are set there,
// against what they were when the window opened. Service Settings' Save keeps
// them, if they changed.
QtObject {
    id: state

    property SessionFacade session
    readonly property TimersController timers: state.session ? state.session.timers : null
    /// Each timer's settings (timer_fields.hpp), in order. One added here has
    /// a uid of this window's ("new 1") until it is kept.
    property var draft: []
    property var saved: []
    property int _made: 0

    /// Start again from service ``serviceId``'s.
    function load(serviceId) {
        state.saved = state.timers ? state.timers.fieldsOfService(serviceId) : []
        state.draft = state.saved
    }

    function hasChanges() {
        return JSON.stringify(state.draft) !== JSON.stringify(state.saved)
    }

    function add(fields) {
        state._made += 1
        state.draft = state.draft.concat([Object.assign({}, fields, { uid: "new " + state._made })])
    }
    function put(fields) {
        state.draft = state.draft.map(function (t) { return t.uid === fields.uid ? fields : t })
    }
    function remove(uid) {
        state.draft = state.draft.filter(function (t) { return t.uid !== uid })
    }
    function move(uid, step) {
        const from = state.draft.findIndex(function (t) { return t.uid === uid })
        if (Reorder.canStep(from, state.draft.length, step))
            state.draft = Reorder.moved(state.draft, from, from + step)
    }

    /// What Save keeps, as updateService takes its ``timers``.
    function change() {
        const was = state.saved.map(function (t) { return t.uid })
        const kept = state.draft.map(function (t) { return t.uid })
        return {
            kept: state.draft.map(function (t) {
                return was.indexOf(t.uid) >= 0 ? t : Object.assign({}, t, { uid: "" })
            }),
            removed: was.filter(function (uid) { return kept.indexOf(uid) < 0 })
        }
    }
}
