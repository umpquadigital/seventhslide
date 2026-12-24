pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// One of a lyrics box's line types under follow-lines: the active line's or
// the other lines'. Each field is the line's own or, left to the box, the
// box's; the controls show what the line is painted in and write the line's
// own. The font's "Same as box" hands the family back.
SidebarSection {
    id: sec
    /// ``active_line`` | ``other_lines``: the properties' prefix.
    required property string line
    readonly property var sel: sec.side.sel
    readonly property string tag: sec.line === "active_line" ? "Active" : "Others"
    /// The span the line's own size is held to (0 hands it back to the box).
    readonly property var sizeRange: sec.dialog.selRanges[sec.line + "_size"]

    /// The line's own value of ``field`` (empty, 0 or null: the box's).
    function own(field) { return sec.sel[sec.line + "_" + field] }

    sectionId: sec.line

    // The family and the size on one row, the B I U and the colour below.
    SidebarRow {
        wide: true
        label: ""
        FontField {
            compact: true
            objectName: "side" + sec.tag + "Font"
            width: sec.width - 20 - 66 - 4
            session: sec.side.session
            noneLabel: qsTr("Same as box")
            value: String(sec.own("family") || "")
            onPicked: function (v) { sec.side.setProp(sec.line + "_family", v) }
        }
        NumberField {
            compact: true
            objectName: "side" + sec.tag + "Size"
            fieldWidth: 66
            step: 2
            minValue: sec.sizeRange ? sec.sizeRange.min : null
            maxValue: sec.sizeRange ? sec.sizeRange.max : null
            value: Number(sec.own("size")) > 0 ? Number(sec.own("size")) : Number(sec.sel.font_size)
            onCommit: function (n) { sec.side.setProp(sec.line + "_size", n) }
        }
    }
    SidebarRow {
        wide: true
        label: ""
        SidebarStyle {
            id: styleStrip
            objectName: "side" + sec.tag + "Style"
            dialog: sec.dialog
            prefix: sec.line + "_"
        }
        Item { width: sec.width - 20 - 8 - styleStrip.width - colorSwatch.width; height: 1 }
        RibbonSwatch {
            id: colorSwatch
            compact: true
            objectName: "side" + sec.tag + "Color"
            letter: "A"
            value: String(sec.own("color") || sec.sel.font_color || "")
            dialogTitle: sec.line === "active_line" ? qsTr("Active line color") : qsTr("Other lines color")
            onEdited: function (v) { sec.side.setProp(sec.line + "_color", v) }
        }
    }
}
