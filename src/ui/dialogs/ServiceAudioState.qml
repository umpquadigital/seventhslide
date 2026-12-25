import QtQuick
import "../js/Fades.js" as Fades

// The audio fades a service sets on each output, as typed in Service
// Settings' Themes page, against what they were when the window opened.
// Service Settings' Save keeps them, if they changed.
QtObject {
    id: state

    /// ``fadesSet`` when the window opened, to tell whether it changed.
    property string loaded: ""
    /// As typed (js/Fades.js), by output id: each "" to follow that output's
    /// own. An output not here has all of them "".
    property var draft: ({})

    /// Start again from ``set``, what the service sets, by output id
    /// (LibraryController.serviceDetails' audioFades).
    function load(set) {
        const typed = {}
        for (const id in set)
            typed[id] = Fades.typed(set[id])
        state.draft = typed
        state.loaded = JSON.stringify(state.fadesSet())
    }

    /// Output ``outputId``'s fields, all of them, as typed.
    function setFades(outputId, typed) {
        state.draft = Object.assign({}, state.draft,
                                    { [outputId]: Object.assign(Fades.typed(null), typed || {}) })
    }

    /// Whether output ``outputId``'s fields set anything of their own.
    function adjusted(outputId) {
        const typed = state.draft[outputId]
        return !!typed && Fades.setsAny(typed)
    }

    /// The fades typed, as numbers, by output id: only the fields set, and
    /// only the outputs setting any, as updateService takes its
    /// ``audioFades``.
    function fadesSet() {
        const out = {}
        for (const id in state.draft) {
            const set = Fades.stored(state.draft[id])
            if (Object.keys(set).length)
                out[id] = set
        }
        return out
    }

    /// Whether anything differs from what was opened.
    function hasChanges() {
        return JSON.stringify(state.fadesSet()) !== state.loaded
    }
}
