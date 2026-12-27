import QtQuick
import SeventhSlide

// The number of the label CueLabelPicker shows: a song section's, or a Bible
// verse's chapter and verse. Nothing for a cue with no label.
Row {
    id: numbers
    required property SlideCuesSession cues
    /// The fields' objectNames start with it.
    required property string named
    readonly property var cue: numbers.cues.current
    readonly property var ranges: numbers.cues.ranges
    readonly property bool bible: Number(numbers.cue.chapter) > 0
    /// ``change``, called, makes the change and answers as the session does.
    signal asked(var change)
    /// Enter was pressed in a field.
    signal submitted()

    spacing: 6
    // A cue with no label keeps the number's room, so what follows stays put.
    width: Math.max(implicitWidth, number.width)
    NumberField {
        id: number
        objectName: numbers.named + "Number"
        accessibleName: qsTr("Number")
        visible: String(numbers.cue.verse_type || "").length > 0
        fieldWidth: 56
        tabFocus: true
        minValue: numbers.ranges.verse_number.min
        maxValue: numbers.ranges.verse_number.max
        value: Number(numbers.cue.verse_number)
        onCommit: function (n) {
            numbers.asked(() => numbers.cues.setVerse(String(numbers.cue.verse_type), n))
        }
        onSubmitted: numbers.submitted()
    }
    NumberField {
        objectName: numbers.named + "Chapter"
        accessibleName: qsTr("Chapter")
        visible: numbers.bible
        fieldWidth: 44
        tabFocus: true
        stepper: false
        minValue: numbers.ranges.chapter.min
        maxValue: numbers.ranges.chapter.max
        value: Number(numbers.cue.chapter)
        onCommit: function (n) { numbers.asked(() => numbers.cues.setScripture(n, Number(numbers.cue.verse))) }
        onSubmitted: numbers.submitted()
    }
    NumberField {
        objectName: numbers.named + "Verse"
        accessibleName: qsTr("Verse")
        visible: numbers.bible
        label: ":"
        fieldWidth: 44
        tabFocus: true
        stepper: false
        minValue: numbers.ranges.verse.min
        maxValue: numbers.ranges.verse.max
        value: Number(numbers.cue.verse)
        onCommit: function (n) { numbers.asked(() => numbers.cues.setScripture(Number(numbers.cue.chapter), n)) }
        onSubmitted: numbers.submitted()
    }
}
