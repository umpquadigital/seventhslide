pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide
import "../../js/ChordLabels.js" as ChordLabels

// The chords of a verse or a cue being typed, over ``words``, whose document
// VerseEditor holds them in: each chord's name over the word it is on, and a
// wash on that word. Put beside ``words``, in the same item; ``refresh`` after
// the words, their chords or their layout change.
Item {
    id: chordMarks
    required property TextEdit words
    /// Each chord as painted: VerseEditor's mark, with where it goes.
    property var marks: []

    x: chordMarks.words.x
    y: chordMarks.words.y
    width: chordMarks.words.width
    height: chordMarks.words.height
    z: 2

    function refresh() {
        const raw = VerseEditor.chordMarks(chordMarks.words) || []
        const painted = []
        // Marks come in document order, so a line's labels come left to right.
        for (let i = 0; i < raw.length; ++i) {
            const m = raw[i]
            const pos = Number(m.position) || 0
            const len = Math.max(1, Number(m.length))
            const a = chordMarks.words.positionToRectangle(pos)
            // Where the run ends: the start of the character after it.
            const b = chordMarks.words.positionToRectangle(pos + len)
            const sameLine = Math.abs(a.y - b.y) < 1.5
            const w = sameLine ? (b.x - a.x) : Math.max(a.width, 8)
            const h = Math.max(12, Math.min(a.height, 16))
            const label = String(m.label || m.chord || "")
            painted.push({
                label: label,
                color: m.color,
                bare: Boolean(m.bare),
                x: a.x,
                y: a.y,
                width: Math.max(6, w),
                height: h,
                labelWidth: labelMetrics.advanceWidth(label)
            })
        }
        const labelXs = ChordLabels.place(painted.map(function (p) {
            return { x: p.x, y: p.y, width: p.labelWidth }
        }), 4)
        for (let i = 0; i < painted.length; ++i)
            painted[i].labelX = labelXs[i]
        chordMarks.marks = painted
    }

    FontMetrics {
        id: labelMetrics
        font.pixelSize: Style.fontCaption
        font.bold: true
    }

    Repeater {
        model: chordMarks.marks
        delegate: Rectangle {
            required property var modelData
            // A bare chord has no word under it to wash.
            visible: !modelData.bare
            x: Number(modelData.x) || 0
            y: Number(modelData.y) || 0
            width: Math.max(6, Number(modelData.width) || 0)
            height: Math.max(12, Number(modelData.height) || 0)
            radius: Style.radiusSmall
            color: String(modelData.color)
            opacity: 0.20
        }
    }
    Repeater {
        model: chordMarks.marks
        delegate: Text {
            required property var modelData
            x: Number(modelData.labelX) || 0
            y: Math.max(0, (Number(modelData.y) || 0) - implicitHeight - 2)
            text: String(modelData.label || "")
            textFormat: Text.PlainText
            color: Qt.lighter(String(modelData.color), 1.35)
            font: labelMetrics.font
        }
    }
}
