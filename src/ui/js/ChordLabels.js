.pragma library

// Chord labels over words, as a lead sheet sets them: each over the
// character it falls on, moved along only where it would run into the label
// before it on its line. The views measure; this only places.

/// Each label's x, for ``marks`` in document order: ``{x, y, width}``, the x
/// of the character it falls on, its line's y and the label's own width. A
/// label starts no sooner than ``gap`` after the one before it on its line; a
/// mark whose y is 1.5 or more from the one before starts a line.
function place(marks, gap) {
    const out = []
    let lineY = NaN
    let freeAt = 0
    for (let i = 0; i < marks.length; ++i) {
        const m = marks[i]
        if (!(Math.abs(m.y - lineY) < 1.5)) {
            lineY = m.y
            freeAt = m.x
        }
        const x = Math.max(m.x, freeAt)
        freeAt = x + m.width + gap
        out.push(x)
    }
    return out
}
