pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The Service panel's toolbar, flat on the panel: the open service's name
// and its menu (Configure Programs, its settings, closing it), Edit (the item,
// or with several stacks the stack it goes to), removing items, adding a
// divider and, at the right, Live, which sends the selected item live, never
// to a Preview (as Shift+double-click does).
// In a program's schedule: the program and its menu (Configure Programs),
// editing and removing entries, an entry's settings, and Exit, which closes
// the program for the library. (Run schedule is the Controller's, in Auto's
// place.)
Rectangle {
    id: svcToolbar
    /// Untyped, since ServicePanel makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var panel // ServicePanel
    Layout.fillWidth: true
    Layout.preferredHeight: Style.controlH + 16
    color: Style.panelBg

    // One of its buttons: pressing it ends a library field edit.
    component ServiceToolButton: AppButton {
        size: "control"
        strokeWidth: 2
        onPressed: svcToolbar.panel.interacted()
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: 5

        // The open service, or the program shown.
        DropdownField {
            Layout.fillWidth: true
            Layout.preferredHeight: Style.controlH
            accessibleName: svcToolbar.panel.servicesHere ? qsTr("Service") : qsTr("Program")
            text: !svcToolbar.panel.servicesHere
                  ? svcToolbar.panel.session.openProgramName
                  : svcToolbar.panel.show.rundown.name.length
                    ? svcToolbar.panel.show.rundown.name
                    : qsTr("No service open")
            icon: svcToolbar.panel.servicesHere ? "" : "tv"
            placeholder: svcToolbar.panel.servicesHere && !svcToolbar.panel.serviceOpen
            pickable: false
            endRoom: svcMenuBtn.width + 1

            FieldMenuButton {
                id: svcMenuBtn
                objectName: "serviceMenuButton"
                icon: "sliders"
                accessibleName: svcToolbar.panel.servicesHere ? qsTr("Service options")
                                                              : qsTr("Program options")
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
                        icon: svcToolbar.panel.servicesHere ? "list" : "tv"
                        label: svcToolbar.panel.servicesHere ? qsTr("Configure services")
                                                             : qsTr("Configure programs")
                        onTriggered: {
                            svcMenu.close()
                            svcToolbar.panel.servicePicker().showPage(svcToolbar.panel.servicesHere
                                                                      ? "services" : "signage")
                        }
                    }
                    // The open service's own; a program is closed with Exit.
                    MenuItemRow {
                        visible: svcToolbar.panel.servicesHere
                        enabled: svcToolbar.panel.serviceOpen
                        icon: "settings"
                        label: qsTr("Edit service")
                        onTriggered: {
                            svcMenu.close()
                            svcToolbar.panel.serviceSettings().openDialog()
                        }
                    }
                    MenuItemRow {
                        visible: svcToolbar.panel.servicesHere
                        enabled: svcToolbar.panel.serviceOpen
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
            icon: "clock"
            enabled: svcToolbar.panel.canSetEntry
            onClicked: svcToolbar.panel.toolEntrySettings()
        }
        ServiceToolButton {
            objectName: "exitProgramButton"
            visible: svcToolbar.panel.scheduleShown
            icon: "exit"
            hint: qsTr("Close the program")
            onClicked: svcToolbar.panel.session.closeProgram()
        }
        ServiceToolButton {
            objectName: "addDividerButton"
            visible: !svcToolbar.panel.scheduleShown
            icon: "divider"
            hint: qsTr("Add divider")
            enabled: svcToolbar.panel.serviceOpen
            onClicked: svcToolbar.panel.openDividerDialog()
        }

        ServiceToolButton {
            objectName: "serviceSendButton"
            visible: !svcToolbar.panel.scheduleShown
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
