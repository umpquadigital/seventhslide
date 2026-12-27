pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The field on a destination that picks its target from a menu: a monitor, a
// virtual camera, a Blackmagic device, that device's video mode, or the sound
// device a sound device destination, display or window plays on. Its label is
// the form row's. The menu keeps whether it is open, as an OptionField's does:
// a target taken closes it, as do Escape, a press anywhere, hiding the field
// (another tab, the window closing) and showing another destination. A target
// refused leaves it open, the reason shown, to pick another.
DropdownField {
    id: pick

    required property OutputDestinationsState dialog
    /// The destination it picks for.
    required property var dest
    /// Which targets it lists: vcam, bmd, bmdmode or sound; for any other, the displays.
    required property string menuKind
    /// The destination's key for the current pick, which the menu checks.
    required property string currentKey

    readonly property string destId: (pick.dest && pick.dest.id) || ""

    /// The targets ``menuKind`` lists, each with its ``key``.
    readonly property var targets: {
        switch (pick.menuKind) {
        case "vcam": return pick.dialog.cameras
        case "bmd": return pick.dialog.bmdDevices
        case "bmdmode": return pick.dialog.bmdModes
        case "sound": return pick.dialog.soundDevices
        default: return pick.dialog.editor ? pick.dialog.editor.displays : []
        }
    }

    function labelOf(target) {
        switch (pick.menuKind) {
        case "bmdmode": return pick.dialog.destBmdModeMenuLabel(pick.destId, target)
        case "sound": return target.key ? target.label : qsTr("None")
        // A device may have no name of its own.
        default: return pick.dialog.destMenuLabel(target.label || target.key, target.assignedOutput)
        }
    }

    /// Put the destination on the target ``key``. The field's own, as a pick
    /// taken reloads the lists, and the row that made it is gone by the time
    /// the change returns.
    function take(key) {
        const taken = pick.dialog.change(() => {
            switch (pick.menuKind) {
            case "bmdmode": return pick.dialog.editor.setBmdMode(pick.destId, key)
            case "sound": return pick.dialog.editor.setSoundDevice(pick.destId, key)
            default: return pick.dialog.editor.setTarget(pick.destId, key)
            }
        })
        if (taken)
            menu.close()
    }

    open: menu.visible
    // It was open for the destination shown before.
    onDestIdChanged: menu.close()

    // The targets are asked for again as it opens: a screen or a device may
    // have come or gone since.
    onClicked: {
        if (!menu.visible)
            pick.dialog.loadTargets(pick.menuKind)
        menu.toggle()
    }

    AppMenu {
        id: menu
        anchorItem: pick
        minWidth: Math.max(196, pick.width)
        maxHeight: 260

        Repeater {
            model: pick.targets
            delegate: MenuItemRow {
                id: targetRow
                required property var modelData
                checkable: true
                checked: targetRow.modelData.key === pick.currentKey
                label: pick.labelOf(targetRow.modelData)
                onTriggered: pick.take(targetRow.modelData.key)
            }
        }
        Text {
            width: parent ? parent.width : implicitWidth
            height: 28
            visible: pick.targets.length === 0
            text: pick.menuKind === "display" ? qsTr("No monitor found")
                : pick.menuKind === "bmd" ? qsTr("No Blackmagic device found")
                : pick.menuKind === "bmdmode" ? qsTr("Choose a device first")
                : qsTr("No device found")
            color: Style.textCaption
            font.pixelSize: Style.fontSmall
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
}
