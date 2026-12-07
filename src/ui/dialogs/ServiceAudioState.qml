import QtQuick
import "../js/Fades.js" as Fades

// The audio fades a service sets on each output, as typed in Service
// Settings' Themes page, against what they were when the window opened.
// Service Settings' Save keeps them, if they changed.
QtObject {
    id: state

    /// What the service sets, by output id ({"<output id>": {fade_in_ms,
    /// ...}}, only the fields each sets: LibraryController.serviceDetails'
    /// audioFades).
    property var saved: ({})
    /// As typed (js/Fades.js), by output id: each "" to follow that output's
    /// own. An output not here has all of them "".
    property var draft: ({})

    /// Start again from ``set`` (by output id, as ``saved``).
    function load(set) {
        state.saved = set || {}
        const typed = {}
        for (const id in state.saved)
            typed[id] = Fades.typed(state.saved[id])
        state.draft = typed
    }

    /// Output ``outputId``'s fields, all of them, as typed.
    function setFades(outputId, typed) {
        const next = Object.assign({}, state.draft)
        next[outputId] = Object.assign(Fades.typed(null), typed || {})
        state.draft = next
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

    /// ``o`` as JSON, its keys (and its objects') in order, to compare.
    function canon(o) {
        if (o === null || typeof o !== "object")
            return JSON.stringify(o)
        return "{" + Object.keys(o).sort().map(function (k) {
            return JSON.stringify(k) + ":" + state.canon(o[k])
        }).join(",") + "}"
    }

    /// Whether anything differs from what was opened.
    function hasChanges() {
        return state.canon(state.fadesSet()) !== state.canon(state.saved)
    }
}
