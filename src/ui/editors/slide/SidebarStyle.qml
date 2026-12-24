import QtQuick
import SeventhSlide

// Bold, italic and underline in the sidebar as one strip: the selection's
// flags ``prefix`` + each of ``parts``, each shown and turned over by its
// part ("bold"). A flag left to the box (null) is the box's own.
RibbonStrip {
    id: strip
    required property SlideEditState dialog
    /// The flags' names before the part: "upcoming_" is upcoming_bold, ...
    property string prefix: ""
    property var parts: ["bold", "italic", "underline"]

    readonly property var glyphs: ({ bold: "B", italic: "I", underline: "U" })
    readonly property var hints: ({ bold: qsTr("Bold"), italic: qsTr("Italic"),
                                    underline: qsTr("Underline") })

    function flag(part) {
        return !!(strip.dialog.sel[strip.prefix + part] ?? strip.dialog.sel[part])
    }

    compact: true
    items: strip.parts.map(part => ({
        id: part,
        label: strip.glyphs[part],
        hint: strip.hints[part],
        bold: part === "bold",
        italic: part === "italic",
        underline: part === "underline",
        on: strip.flag(part)
    }))
    onClicked: function (part) {
        strip.dialog.setProp(strip.prefix + part, !strip.flag(part))
    }
}
