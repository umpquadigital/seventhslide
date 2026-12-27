import QtQuick
import SeventhSlide

// A sidebar row of one choice from a fixed set, by its name in the property
// table (or a theme setting's, ``from: "setting"``): a RibbonDropdown over
// ``options`` that shows the value and writes the one picked.
SidebarRow {
    id: row
    required property SlideEditState dialog
    required property string prop
    /// selection | setting
    property string from: "selection"
    property alias controlName: choice.objectName
    property alias options: choice.options
    property alias fieldWidth: choice.fieldWidth

    RibbonDropdown {
        id: choice
        compact: true
        fieldWidth: 110
        value: String(row.from === "setting" ? row.dialog.setting(row.prop) : row.dialog.sel[row.prop])
        onPicked: function (v) {
            if (row.from === "setting")
                row.dialog.setSetting(row.prop, v)
            else
                row.dialog.setProp(row.prop, v)
        }
    }
}
