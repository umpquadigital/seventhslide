pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// A field that holds a set of choices - which item types a stack receives:
// it reads as a summary ("Bibles", "Images, Videos", "Nothing") and opens a
// checklist that stays open while boxes are ticked. ``model`` is a list of
// { id, label, icon, locked } (icon: an image URL; a locked item cannot be
// changed); ``checkedIds`` the ids ticked.
// The caller owns the set: ``toggled(id)`` asks it to flip one.
DropdownField {
    id: field
    property var model: []
    property var checkedIds: []
    readonly property var _names: field.model.filter(m => field.checkedIds.includes(m.id)).map(m => m.label)
    /// How many of ``model`` are ticked.
    readonly property int checkedCount: field._names.length
    /// What it says when more than three are ticked, counting
    /// ``checkedCount``.
    property string manyText: qsTr("%n selected", "", field.checkedCount)
    /// What it says when none is ticked.
    property string noneText: qsTr("Nothing")
    signal toggled(string id)

    text: field.checkedCount === 0 ? field.noneText
        : field.checkedCount > 3 ? field.manyText : field._names.join(", ")
    placeholder: field.checkedCount === 0
    open: menu.visible
    onClicked: menu.toggle()

    AppMenu {
        id: menu
        anchorItem: field
        minWidth: field.width

        Repeater {
            model: field.model
            delegate: MenuItemRow {
                required property var modelData
                checkable: true
                several: true
                checked: field.checkedIds.includes(modelData.id)
                iconSource: modelData.icon || ""
                label: modelData.label
                enabled: !modelData.locked
                onTriggered: field.toggled(modelData.id)
            }
        }
    }
}
