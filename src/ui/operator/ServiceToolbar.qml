pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The Service panel's toolbar, flat on the panel: the service picker, with a
// menu of the open service's own at its end (its settings, closing it), Edit
// (the item, or with several stacks the stack it goes to), removing items,
// adding a divider and, at the right, Live, which sends the selected item
// live, never to a Preview (as Shift+double-click does).
// In a program's schedule: the program, editing and removing entries, an
// entry's settings, and Exit, which closes the program for the library. (Run
// schedule is the Controller's, in Auto's place.)
Rectangle {
    id: svcToolbar
    /// Untyped, since ServicePanel makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var panel // ServicePanel
    Layout.fillWidth: true
    Layout.preferredHeight: Style.controlH + 16
    color: Style.panelBg

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: 5

        // The open service, or the program shown: opens Configure Programs
        // on its page.
        DropdownField {
            Layout.fillWidth: true
            Layout.preferredHeight: Style.controlH
            accessibleName: svcToolbar.panel.servicesHere ? qsTr("Service") : qsTr("Program")
            text: !svcToolbar.panel.servicesHere
                  ? svcToolbar.panel.session.openProgramName
                  : svcToolbar.panel.show.rundown.name.length
                    ? svcToolbar.panel.show.rundown.name
                    : qsTr("Select service…")
            icon: svcToolbar.panel.servicesHere ? "" : "tv"
            placeholder: svcToolbar.panel.servicesHere && !svcToolbar.panel.serviceOpen
            open: svcToolbar.panel.pickerOpen
            onPressed: svcToolbar.panel.interacted()
            onClicked: svcToolbar.panel.servicePicker().showPage(svcToolbar.panel.servicesHere
                                                                 ? "services" : "signage")
            endRoom: svcMenuBtn.visible ? svcMenuBtn.width + 1 : 0

            FieldMenuButton {
                id: svcMenuBtn
                objectName: "serviceMenuButton"
                visible: !svcToolbar.panel.scheduleShown
                enabled: svcToolbar.panel.serviceOpen
                icon: "sliders"
                accessibleName: qsTr("Service options")
                open: svcMenu.visible
                onPressed: svcToolbar.panel.interacted()
                onClicked: svcMenu.toggle()

                HintTip {
                    text: svcMenuBtn.accessibleName
                    shown: svcMenuBtn.hovered
                    down: svcMenu.visible
                }
                AppMenu {
                    id: svcMenu
                    anchorItem: svcMenuBtn
                    alignRight: true

                    MenuItemRow {
                        enabled: svcToolbar.panel.servicesHere
                        icon: "settings"
                        label: qsTr("Service settings")
                        onTriggered: {
                            svcMenu.close()
                            svcToolbar.panel.serviceSettings().openDialog()
                        }
                    }
                    MenuItemRow {
                        icon: "exit"
                        label: qsTr("Close service")
                        onTriggered: {
                            svcMenu.close()
                            svcToolbar.panel.closeService()
                        }
                    }
                }
            }
        }

        // With one stack there is only the item to edit: no menu.
        ServiceToolButton {
            id: svcEditBtn
            objectName: "serviceEditButton"
            panel: svcToolbar.panel
            icon: "pen"
            hint: qsTr("Edit")
            menuOpen: svcEditMenu.visible || stackMenu.visible
            enabled: svcToolbar.panel.canEditItem || svcToolbar.panel.canSetItemStack
                     || svcToolbar.panel.canEditActions
            onClicked: {
                if (svcToolbar.panel.itemStacksShown)
                    svcEditMenu.toggle()
                else
                    svcToolbar.panel.toolEditItem()
            }

            AppMenu {
                id: svcEditMenu
                anchorItem: svcEditBtn

                MenuItemRow {
                    enabled: svcToolbar.panel.canEditItem
                    icon: "pen"
                    label: qsTr("Edit item")
                    onTriggered: {
                        svcEditMenu.close()
                        svcToolbar.panel.toolEditItem()
                    }
                }
                MenuItemRow {
                    enabled: svcToolbar.panel.canSetItemStack
                    icon: "layers"
                    label: qsTr("Edit stack")
                    onTriggered: {
                        svcEditMenu.close()
                        svcToolbar.panel.stackMenuIds = svcToolbar.panel.stackableIds()
                        if (svcToolbar.panel.stackMenuIds.length)
                            stackMenu.openAt()
                    }
                }
                MenuItemRow {
                    enabled: svcToolbar.panel.canEditActions
                    icon: "bolt"
                    label: qsTr("Edit actions")
                    onTriggered: {
                        svcEditMenu.close()
                        svcToolbar.panel.openActions()
                    }
                }
            }
            StackSendMenu {
                id: stackMenu
                show: svcToolbar.panel.show
                anchorItem: svcEditBtn
                readonly property var selectionPin: svcToolbar.panel.selectionStackPin()
                mixed: stackMenu.selectionPin.mixed
                chosenId: stackMenu.selectionPin.pin
                defaultLabel: svcToolbar.panel.selectionTypeDefaultLabel()
                onPicked: function (stackId) { svcToolbar.panel.applyStackToMenuIds(stackId) }
            }
        }
        ServiceToolButton {
            panel: svcToolbar.panel
            icon: "trash"
            hint: qsTr("Delete")
            enabled: svcToolbar.panel.hasItemSelection
            onClicked: svcToolbar.panel.toolDeleteItem()
        }
        // A schedule's: the selected item's settings, and Exit.
        ServiceToolButton {
            objectName: "entrySettingsButton"
            hint: qsTr("Item settings")
            visible: svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "clock"
            enabled: svcToolbar.panel.canSetEntry
            onClicked: svcToolbar.panel.toolEntrySettings()
        }
        ServiceToolButton {
            objectName: "exitProgramButton"
            visible: svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "exit"
            hint: qsTr("Close the program")
            onClicked: svcToolbar.panel.session.closeProgram()
        }
        ServiceToolButton {
            objectName: "addDividerButton"
            visible: !svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "divider"
            hint: qsTr("Add divider")
            enabled: svcToolbar.panel.serviceOpen
            onClicked: svcToolbar.panel.openDividerDialog()
        }

        ServiceToolButton {
            objectName: "serviceSendButton"
            visible: !svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "broadcast"
            label: qsTr("Live")
            primary: true
            enabled: svcToolbar.panel.serviceOpen && svcToolbar.panel.itemSelectionCount === 1
                     && svcToolbar.panel.selectedItemType !== "divider"
            onClicked: {
                const row = svcToolbar.panel.rowOfItem(svcToolbar.panel.selectedItemId)
                if (row >= 0)
                    svcToolbar.panel.show.live.selectServiceItem(row, true)
            }
        }
    }
}
