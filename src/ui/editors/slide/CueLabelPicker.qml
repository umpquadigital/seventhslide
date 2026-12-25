import QtQuick
import SeventhSlide

// The label of the cue picked, for the Cues ribbon and the Edit cues window:
// none, a song's section or a Bible verse. CueLabelNumber has its number.
RibbonDropdown {
    id: picker
    required property SlideCuesSession cues
    readonly property var cue: picker.cues ? picker.cues.current : ({})
    /// ``change``, called, makes the change and answers as the session does.
    signal asked(var change)

    accessibleName: qsTr("Label")
    options: [{ value: "", label: qsTr("No label") }].concat(
                 (picker.cues ? picker.cues.verseTypes : []).map(type => ({ value: type, label: type })),
                 [{ value: "bible", label: qsTr("Bible verse") }])
    value: Number(picker.cue.chapter) > 0 ? "bible" : String(picker.cue.verse_type || "")
    onPicked: function (v) {
        if (v === picker.value)
            return
        const cues = picker.cues
        const number = Number(picker.cue.verse_number)
        if (v === "bible")
            picker.asked(() => cues.setScripture(1, 1))
        else
            picker.asked(() => cues.setVerse(v, number))
    }
}
