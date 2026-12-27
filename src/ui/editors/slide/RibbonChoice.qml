pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// An icon on the ribbon with a split caret whose menu picks one of
// ``options``, [{value, label}], the current ``value`` checked: bullets,
// line spacing, columns. The icon's press is ``picked(defaultValue)`` when
// there is a ``defaultValue``, or opens the menu.
RibbonButton {
    id: choice
    property var options: []
    property var value
    /// What a press on the icon itself picks; undefined opens the menu.
    property var defaultValue
    signal picked(var value)

    splitMenu: true
    menuOpen: choiceMenu.visible

    onClicked: {
        if (choice.defaultValue === undefined)
            choiceMenu.toggle()
        else
            choice.picked(choice.defaultValue)
    }
    onMenuClicked: choiceMenu.toggle()

    AppMenu {
        id: choiceMenu
        anchorItem: choice
        minWidth: 120
        Repeater {
            model: choice.options
            delegate: MenuItemRow {
                required property var modelData
                label: String(modelData.label)
                checkable: true
                checked: modelData.value === choice.value
                onTriggered: {
                    choiceMenu.close()
                    choice.picked(modelData.value)
                }
            }
        }
    }
}
