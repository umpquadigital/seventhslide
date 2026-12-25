pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The settings of the stack picked on the Stacks page, in grouped rows: its
// name, what it receives, its icon, whether it has a Preview and, a signage
// program's, whether it loops.
GroupList {
    id: details

    required property SettingsStacksState dialog
    readonly property string stackId: details.dialog.shownStackId
    readonly property var stack: details.dialog.stackRow(details.stackId)
    /// The show's stacks each have a Loop (a signage program's).
    property bool loopsKept: false

    /// The name being typed, and whose it is; "" for none. It is that stack's
    /// even when another is picked before the field is left.
    property string draftId: ""
    property string draft: ""

    /// Keep the name typed. Kept a moment later: picking another stack ends an
    /// edit, and a rename then would change the list in the middle of that.
    function keepName() {
        const id = details.draftId
        details.draftId = ""
        if (id.length && details.dialog.stackDisplayIndex(id) >= 0)
            Qt.callLater(details.dialog.renameStack, id, details.draft)
    }
    /// Put the caret in the name, all of it selected: a new stack's.
    function editName() {
        nameField.focusInput()
        nameField.selectAll()
    }
    onStackIdChanged: details.keepName()

    SettingRow {
        label: qsTr("Name")
        DialogField {
            id: nameField
            objectName: "stackName"
            width: Style.fieldLongW
            placeholder: qsTr("Name")
            text: details.dialog.stackName(details.stackId)
            onEdited: function (value) {
                details.draft = value
                details.draftId = details.stackId
            }
            onCommitted: details.keepName()
        }
    }
    // Ticked, a type comes here from the stack that had it; unticked, it goes
    // back to the fallback stack.
    SettingRow {
        label: qsTr("Default reception")
        ChecklistField {
            id: receivesField
            objectName: "stackReceives"
            width: Style.fieldLongW
            manyText: qsTr("%n item type(s)", "", receivesField.checkedCount)
            model: details.dialog.receivesModel(details.stackId).map(function (item) {
                item.icon = Icons.url(item.glyph, Style.iconIdle, 2)
                return item
            })
            checkedIds: details.dialog.receivedKeys(details.stackId)
            onToggled: function (key) { details.dialog.toggleReceives(details.stackId, key) }
        }
    }
    SettingRow {
        label: qsTr("Icon")
        IconPickerButton {
            icons: details.dialog.show ? details.dialog.show.stacks.iconIds() : []
            current: details.stack ? details.stack.icon : ""
            onPicked: function (id) { details.dialog.setStackIcon(details.stackId, id) }
        }
    }
    SettingRow {
        label: qsTr("Preview")
        ToggleSwitch {
            objectName: "stackPreview"
            checked: !!details.stack && !!details.stack.preview
            onToggled: details.dialog.setPreview(details.stackId, !checked)
        }
    }
    SettingRow {
        visible: details.loopsKept
        label: qsTr("Loop")
        ToggleSwitch {
            objectName: "stackLoop"
            checked: !!details.stack && !!details.stack.loop
            onToggled: details.dialog.setLoop(details.stackId, !checked)
        }
    }
}
