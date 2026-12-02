import QtQuick
import SeventhSlide

// One of a fixed set of the selection's in the sidebar, by its name in the
// property table (or a theme setting's, ``from: "setting"``): a RibbonDropdown
// over ``options`` that shows the value and writes the one picked.
RibbonDropdown {
    id: choice
    required property SlideEditState dialog
    required property string prop
    /// selection | setting
    property string from: "selection"

    compact: true
    fieldWidth: 110
    value: String(choice.from === "setting" ? choice.dialog.setting(choice.prop)
                                            : choice.dialog.sel[choice.prop])
    onPicked: function (v) {
        if (choice.from === "setting")
            choice.dialog.setSetting(choice.prop, v)
        else
            choice.dialog.setProp(choice.prop, v)
    }
}
