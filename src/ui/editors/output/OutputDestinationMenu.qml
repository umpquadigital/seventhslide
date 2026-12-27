pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The menu a destination's picker (DestinationPicker) opens to pick its
// target: a screen, a virtual camera, a Blackmagic device or mode, or the
// sound device a sound device destination, display or window plays on. The
// current one is checked. A target taken closes the menu; one refused leaves
// it open, the reason shown, to pick another.
AppMenu {
    id: menu

    /// The destinations' state.
    required property OutputDestinationsState dialog
    /// Which targets it lists: display, vcam, bmd, bmdmode or sound.
    property string kind: "display"
    /// The destination it picks for.
    property string destId: ""
    /// The destination's current target, which is checked.
    property string currentKey: ""

    /// The targets of that kind, each with its ``key``.
    readonly property var targets: {
        switch (menu.kind) {
        case "vcam": return menu.dialog.cameras
        case "bmd": return menu.dialog.bmdDevices
        case "bmdmode": return menu.dialog.bmdModes
        case "sound": return menu.dialog.soundDevices
        default: return menu.dialog.editor ? menu.dialog.editor.displays : []
        }
    }

    function labelOf(target) {
        switch (menu.kind) {
        case "bmdmode": return menu.dialog.destBmdModeMenuLabel(menu.destId, target)
        case "sound": return target.key ? target.label : qsTr("None")
        // A device may have no name of its own.
        default: return menu.dialog.destMenuLabel(target.label || target.key, target.assignedOutput)
        }
    }

    /// Put the destination on the target ``key``. The menu's own, as a pick
    /// taken reloads the lists, and the row that made it is gone by the time
    /// the change returns.
    function pick(key) {
        const taken = menu.dialog.change(() => {
            switch (menu.kind) {
            case "vcam": return menu.dialog.editor.setCamera(menu.destId, key)
            case "bmd": return menu.dialog.editor.setBmdDevice(menu.destId, key)
            case "bmdmode": return menu.dialog.editor.setBmdMode(menu.destId, key)
            case "sound": return menu.dialog.editor.setSoundDevice(menu.destId, key)
            default: return menu.dialog.editor.setScreen(menu.destId, key)
            }
        })
        if (taken)
            menu.close()
    }

    // Past this the rows scroll.
    maxHeight: 260

    Repeater {
        model: menu.targets
        delegate: MenuItemRow {
            id: targetRow
            required property var modelData
            checkable: true
            checked: targetRow.modelData.key === menu.currentKey
            label: menu.labelOf(targetRow.modelData)
            onTriggered: menu.pick(targetRow.modelData.key)
        }
    }
    Text {
        width: parent ? parent.width : implicitWidth
        height: 28
        visible: menu.targets.length === 0
        text: menu.kind === "display" ? qsTr("No monitor found")
            : menu.kind === "bmd" ? qsTr("No Blackmagic device found")
            : menu.kind === "bmdmode" ? qsTr("Choose a device first")
            : qsTr("No device found")
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
}
