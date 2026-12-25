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

    /// The state this shows. Every `menu.dialog.` below is its interface to it.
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
        // A device may have no name of its own.
        const name = target.label || target.key
        switch (menu.kind) {
        case "bmd": {
            const user = target.assignedOutput
            return user && user !== menu.dialog.outputName ? name + " \u2014 " + user : name
        }
        case "bmdmode": return menu.dialog.destBmdModeMenuLabel(menu.destId, target)
        case "sound": return target.key ? target.label : qsTr("None")
        default: return menu.dialog.destMenuLabel(name, target.assignedOutput)
        }
    }

    /// Put the destination on the target ``key``. The menu's own, as a pick
    /// taken reloads the lists, and the row that made it is gone by the time
    /// the setter returns.
    function pick(key) {
        const taken = menu.kind === "vcam" ? menu.dialog.setDestinationCamera(menu.destId, key)
                    : menu.kind === "bmd" ? menu.dialog.setDestinationBmdDevice(menu.destId, key)
                    : menu.kind === "bmdmode" ? menu.dialog.setDestinationBmdMode(menu.destId, key)
                    : menu.kind === "sound" ? menu.dialog.setDestinationSoundDevice(menu.destId, key)
                    : menu.dialog.setDestinationScreen(menu.destId, key)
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
