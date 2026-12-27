pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A dropdown over ``options`` (``[{value, label, note, icon}]``), showing the
// one whose value is ``value``, or ``emptyText`` for none; each option's note
// sits at its right in the menu. ``picked`` asks for another; the caller sets
// ``value``. With no options, no menu opens.
DropdownField {
    id: field
    property var options: []
    property var value
    property string emptyText: ""
    /// The menu's right edge is under the field's, not its left: for a short
    /// field at the right of a row, whose menu is wider than it.
    property alias menuAlignRight: menu.alignRight
    /// The menu's items scroll past this height.
    property alias menuMaxHeight: menu.maxHeight
    readonly property var _chosen: field.options.find(o => o.value === field.value)
    signal picked(var value)

    implicitWidth: Style.fieldMediumW
    text: field._chosen?.label ?? field.emptyText
    icon: field._chosen?.icon ?? ""
    placeholder: !field._chosen
    open: menu.visible
    onClicked: {
        if (field.options.length)
            menu.toggle()
    }

    AppMenu {
        id: menu
        anchorItem: field
        minWidth: field.width
        Repeater {
            // Built when it opens: a window can have many of these.
            model: menu.visible ? field.options : []
            delegate: MenuItemRow {
                required property var modelData
                checkable: true
                checked: modelData.value === field.value
                icon: modelData.icon || ""
                label: modelData.label
                shortcut: modelData.note || ""
                onTriggered: {
                    menu.close()
                    field.picked(modelData.value)
                }
            }
        }
    }
}
