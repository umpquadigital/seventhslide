import QtQuick
import SeventhSlide

// How the slides of a theme's lyrics or passage box break: as many lines as
// fit the box, a fixed number of lines, or as another output's do (words too
// big for one of those shrink to fit).
RibbonDropdown {
    id: breaks
    required property SlideEditState dialog
    /// The box's lines can be counted: a lyrics box's, not a passage's.
    property bool countable: false
    /// fit | fixed | output
    readonly property string mode: breaks.dialog.setting("slide_breaks") || ""
    /// The id of the output followed; empty for none.
    readonly property string followed: breaks.dialog.setting("slide_breaks_from") || ""
    /// The other outputs: [{value: id, label}].
    readonly property var others: {
        const outputs = breaks.dialog.show ? breaks.dialog.show.outputs : null
        const own = breaks.dialog.edit ? breaks.dialog.edit.output : ""
        const out = []
        for (let i = 0; outputs && i < outputs.ids.length; ++i) {
            if (outputs.names[i] !== own)
                out.push({ value: outputs.ids[i], label: outputs.names[i] })
        }
        return out
    }
    /// What the output may be picked from: the others, after the one followed
    /// when it is not among them (its slides then break to fit).
    readonly property var outputs: breaks.followed.length === 0 || breaks.others.some(o => o.value === breaks.followed)
                                   ? breaks.others
                                   : [{ value: breaks.followed, label: qsTr("Unavailable") }].concat(breaks.others)

    function pick(mode) {
        if (mode === breaks.mode)
            return
        const output = mode === "output" ? breaks.others[0].value : ""
        breaks.dialog.themeEdit(() => breaks.dialog.edit.theme.setSlideBreaks(mode, output))
    }

    compact: true
    fieldWidth: 130
    value: breaks.mode
    options: {
        const out = [{ value: "fit", label: qsTr("Fit to box") }]
        if (breaks.countable)
            out.push({ value: "fixed", label: qsTr("Fixed") })
        if (breaks.outputs.length > 0)
            out.push({ value: "output", label: qsTr("Follow output") })
        return out
    }
    onPicked: mode => breaks.pick(mode)
}
