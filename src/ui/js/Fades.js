.pragma library

// An audio fade set as a form types it, and back. Stored, a set names only
// what it sets: {fade_in_ms: 500, on_play_pause: true}. Typed, each length is
// a string of milliseconds, "" for none of its own, and ``on_play_pause`` is
// "on", "off" or "" (none of its own). An output's set has all of them.

/// The lengths, in the order a form shows them.
var lengths = ["fade_in_ms", "fade_out_ms", "overlap_ms"]

/// ``set`` (stored; null for nothing set) as a form shows it.
function typed(set) {
    const out = {}
    for (const key of lengths)
        out[key] = set && set[key] !== undefined ? String(set[key]) : ""
    out.on_play_pause = set && set.on_play_pause !== undefined
                        ? (set.on_play_pause ? "on" : "off") : ""
    return out
}

/// What ``form`` (typed) sets, as numbers: only the lengths typed, and
/// ``on_play_pause`` only when it is "on" or "off".
function stored(form) {
    const out = {}
    for (const key of lengths) {
        const n = parseInt(form[key], 10)
        if (!isNaN(n))
            out[key] = n
    }
    if (form.on_play_pause.length)
        out.on_play_pause = form.on_play_pause === "on"
    return out
}

/// ``form`` with field ``key`` typed as ``text``.
function withField(form, key, text) {
    return Object.assign({}, form, { [key]: text })
}
