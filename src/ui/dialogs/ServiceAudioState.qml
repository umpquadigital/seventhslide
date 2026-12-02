import QtQuick

// The audio fades a service sets on each output, as typed in Service
// Settings' Themes page, against what they were when the window opened.
// Service Settings' Save keeps them, if they changed.
QtObject {
    id: state

    /// What the service sets, by output id ({"<output id>": {fade_in_ms,
    /// ...}}, only the fields each sets: LibraryController.serviceDetails'
    /// audioFades).
    property var saved: ({})
    /// As typed, by output id: {fade_in_ms, fade_out_ms, overlap_ms}, each ""
    /// to follow that output's own, and on_play_pause "on", "off" or "" (the
    /// output's). An output not here has all of them "".
    property var draft: ({})

    readonly property var _fields: ["fade_in_ms", "fade_out_ms", "overlap_ms"]

    /// Start again from ``set`` (by output id, as ``saved``).
    function load(set) {
        state.saved = set || {}
        const typed = {}
        for (const id in state.saved)
            typed[id] = state.fadesAsTyped(state.saved[id])
        state.draft = typed
    }

    /// ``set`` ({key: ms} for the fields set) as the fields show it: "" for
    /// each not set.
    function fadesAsTyped(set) {
        const out = {}
        for (const key of state._fields)
            out[key] = set && set[key] !== undefined ? String(set[key]) : ""
        out.on_play_pause = set && set.on_play_pause !== undefined
                            ? (set.on_play_pause ? "on" : "off") : ""
        return out
    }

    /// Output ``outputId``'s fields, all of them, as typed (``fadesAsTyped``'s).
    function setFades(outputId, typed) {
        const next = Object.assign({}, state.draft)
        next[outputId] = Object.assign(state.fadesAsTyped(null), typed || {})
        state.draft = next
    }

    /// Whether output ``outputId``'s fields set anything of their own.
    function adjusted(outputId) {
        const typed = state.draft[outputId]
        if (!typed)
            return false
        return state._fields.some(function (key) { return !isNaN(parseInt(typed[key], 10)) })
            || typed.on_play_pause.length > 0
    }

    /// The fades typed, as numbers, by output id: only the fields set, and
    /// only the outputs setting any, as updateService takes its
    /// ``audioFades``.
    function fadesSet() {
        const out = {}
        for (const id in state.draft) {
            const typed = state.draft[id]
            const set = {}
            for (const key of state._fields) {
                const n = parseInt(typed[key], 10)
                if (!isNaN(n))
                    set[key] = n
            }
            if (typed.on_play_pause.length)
                set.on_play_pause = typed.on_play_pause === "on"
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
