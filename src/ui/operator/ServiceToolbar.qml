pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The Service panel's toolbar, flat on the panel: the service picker, Edit
// (the item, or with several stacks the stack it goes to), removing items, ⋯
// (a divider, playing items together, the service's settings, closing it)
// and, at the right, Live, which sends the selected item live, never to a
// Preview (as Shift+double-click does).
// In a program's schedule: the program, editing and removing entries, an
// entry's settings, and Exit, which closes the program for the library. (Run
// schedule is the Controller's, in Auto's place.)
Rectangle {
    id: svcToolbar
    /// Untyped, since ServicePanel makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var panel // ServicePanel
    required property Popup stackMenu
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
                  ? (svcToolbar.panel.session ? svcToolbar.panel.session.openProgramName : "")
                  : svcToolbar.panel.show && svcToolbar.panel.show.rundown.name.length
                    ? svcToolbar.panel.show.rundown.name
                    : qsTr("Select service…")
            icon: svcToolbar.panel.servicesHere ? "" : "tv"
            placeholder: svcToolbar.panel.servicesHere && !svcToolbar.panel.serviceOpen
            open: svcToolbar.panel.pickerOpen
            onPressed: svcToolbar.panel.interacted()
            onClicked: svcToolbar.panel.servicePicker().showPage(svcToolbar.panel.servicesHere
                                                                 ? "services" : "signage")
        }

        // With one stack there is only the item to edit: no menu.
        ServiceToolButton {
            id: svcEditBtn
            objectName: "serviceEditButton"
            panel: svcToolbar.panel
            icon: "pen"
            hint: qsTr("Edit")
            menuOpen: svcEditMenu.visible || svcToolbar.stackMenu.visible
            enabled: svcToolbar.panel.canEditItem || svcToolbar.panel.canSetItemStack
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
                        svcToolbar.panel.openStackMenu(svcEditBtn)
                    }
                }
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
            id: svcAddBtn
            visible: !svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "more"
            hint: qsTr("More")
            enabled: svcToolbar.panel.serviceOpen
            onClicked: svcAddMenu.toggle()

            AppMenu {
                id: svcAddMenu
                anchorItem: svcAddBtn
                alignRight: true

                MenuItemRow {
                    icon: "divider"
                    label: qsTr("Add divider")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.openDividerDialog()
                    }
                }
                MenuItemRow {
                    visible: svcToolbar.panel.stacksActive
                    enabled: svcToolbar.panel.canLinkItems
                    icon: "chain"
                    label: (svcToolbar.panel.selectionLinkableCount === 1
                            && svcToolbar.panel.selectionIsLinked)
                           ? qsTr("Unlink") : qsTr("Play together")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.linkSelectedItems()
                    }
                }
                MenuRule {}
                MenuItemRow {
                    enabled: svcToolbar.panel.servicesHere
                    icon: "settings"
                    label: qsTr("Service settings")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.serviceSettings().openDialog()
                    }
                }
                MenuItemRow {
                    icon: "exit"
                    label: qsTr("Close service")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.closeService()
                    }
                }
            }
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
