pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The controller's options menu (the ⋯ button): auto advance, follow live,
// auto scroll, and clearing the stack.
AppMenu {
    id: ctrlMenu
    /// Untyped, since ControllerColumn makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var column // ControllerColumn
    /// The button it drops from.
    required property Item button
    anchorItem: ctrlMenu.button
    alignRight: true
    minWidth: 220

    MenuHeading {
        text: qsTr("Line controller")
    }

    ControllerMenuOptionRow {
        label: qsTr("Follow live line")
        checked: ctrlMenu.column.autoScroll
        onToggled: function (on) {
            ctrlMenu.column.autoScroll = on
            if (on)
                ctrlMenu.column.followLiveAfterNav(true)
        }
    }

    // A program's stacks go by its schedule (StackController refuses).
    Column {
        id: advance
        width: parent.width
        visible: !ctrlMenu.column.scheduled

        MenuRule {}

        MenuHeading {
            text: qsTr("Auto-advance")
        }

        Item {
            width: advance.width
            height: Style.menuControlRowH
            Text {
                anchors.left: parent.left
                anchors.leftMargin: Style.menuInset
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Interval")
                color: Style.menuInk
                font.pixelSize: Style.fontBody
            }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: Style.menuInset
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                DialogField {
                    width: 48
                    horizontalAlignment: TextInput.AlignHCenter
                    inputMethodHints: Qt.ImhDigitsOnly
                    maximumLength: 4
                    // Digits alone: an IntValidator takes "1,000", which
                    // parseInt reads as 1. StackController keeps it to an hour.
                    validator: RegularExpressionValidator { regularExpression: /\d*/ }
                    text: String(ctrlMenu.column.autoAdvanceIntervalSec)
                    onCommitted: function (v) {
                        const n = parseInt(v, 10)
                        if (n >= 1)
                            ctrlMenu.column.patchFocusedAdvance({ intervalSec: n })
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("s")
                    color: Style.textMuted
                    font.pixelSize: Style.fontBody
                }
            }
        }

        ControllerMenuOptionRow {
            label: qsTr("Loop")
            checked: ctrlMenu.column.autoAdvanceLoop
            onToggled: function (on) { ctrlMenu.column.patchFocusedAdvance({ loop: on }) }
        }
    }

    // "Clear stack" acts on the focused stack.
    Column {
        width: parent.width
        visible: ctrlMenu.column.stackTabsVisible

        MenuRule {}

        MenuHeading {
            text: qsTr("Stacks")
        }

        MenuItemRow {
            label: qsTr("Clear stack")
            danger: true
            onTriggered: {
                ctrlMenu.close()
                // The stack the Controller shows, and no other.
                if (ctrlMenu.column.show && ctrlMenu.column.focusedEntry)
                    ctrlMenu.column.show.stacks.clearStack(ctrlMenu.column.focusedEntry.id)
            }
        }

        MenuItemRow {
            label: qsTr("Clear all stacks")
            danger: true
            onTriggered: {
                ctrlMenu.close()
                if (ctrlMenu.column.show)
                    ctrlMenu.column.show.stacks.clearAllStacks()
            }
        }
    }
}
