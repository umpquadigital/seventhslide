import QtQuick
import SeventhSlide

// A sidebar row of one flag, by its name in the property table (or a theme
// setting's, ``from: "setting"``): a ToggleSwitch that shows it and turns it
// over.
SidebarRow {
    id: row
    required property SlideEditState dialog
    required property string prop
    /// selection | setting
    property string from: "selection"
    property alias controlName: toggle.objectName
    /// Turns off the switch alone: with the whole row off it would not fade.
    property alias controlEnabled: toggle.enabled

    ToggleSwitch {
        id: toggle
        checked: !!(row.from === "setting" ? row.dialog.setting(row.prop) : row.dialog.sel[row.prop])
        onToggled: {
            if (row.from === "setting")
                row.dialog.setSetting(row.prop, !toggle.checked)
            else
                row.dialog.setProp(row.prop, !toggle.checked)
        }
    }
}
