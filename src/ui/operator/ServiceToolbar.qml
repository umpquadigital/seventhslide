pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The Service panel's toolbar, flat on the panel: the service picker, editing
// and removing items, the stack menu, the service settings (where the service
// is exported) and ⋯ (a divider, playing items together, closing the service).
// In a program's schedule: the program, editing and removing entries, the
// stack menu, an entry's settings, and Exit, which closes the program for the
// library. (Run schedule is the Controller's, in Auto's place.)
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
            Layout.maximumWidth: 10000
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

        ServiceToolButton {
            panel: svcToolbar.panel
            icon: "pen"
            Accessible.name: qsTr("Edit")
            enabled: svcToolbar.panel.canEditItem
            onClicked: svcToolbar.panel.toolEditItem()
        }
        ServiceToolButton {
            panel: svcToolbar.panel
            icon: "trash"
            Accessible.name: qsTr("Delete")
            enabled: svcToolbar.panel.hasItemSelection
            onClicked: svcToolbar.panel.toolDeleteItem()
        }
        ServiceToolButton {
            id: svcStackBtn
            objectName: "itemStackButton"
            panel: svcToolbar.panel
            icon: "layers"
            Accessible.name: qsTr("Stack")
            visible: svcToolbar.panel.itemStacksShown
            enabled: svcToolbar.panel.canSetItemStack
            onClicked: {
                if (svcToolbar.stackMenu.opened)
                    svcToolbar.stackMenu.close()
                else
                    svcToolbar.panel.openStackMenu(svcStackBtn)
            }
        }
        // A schedule's: the selected item's settings, and Exit.
        ServiceToolButton {
            objectName: "entrySettingsButton"
            visible: svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "clock"
            Accessible.name: qsTr("Item Settings")
            enabled: svcToolbar.panel.canSetEntry
            onClicked: svcToolbar.panel.toolEntrySettings()
        }
        ServiceToolButton {
            objectName: "exitProgramButton"
            visible: svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "exit"
            Accessible.name: qsTr("Close the program")
            onClicked: svcToolbar.panel.session.closeProgram()
        }
        ServiceToolButton {
            visible: !svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "settings"
            Accessible.name: qsTr("Service Settings")
            enabled: svcToolbar.panel.serviceOpen && svcToolbar.panel.servicesHere
            onClicked: svcToolbar.panel.serviceSettings().openDialog()
        }
        ServiceToolButton {
            id: svcAddBtn
            visible: !svcToolbar.panel.scheduleShown
            panel: svcToolbar.panel
            icon: "more"
            Accessible.name: qsTr("More")
            enabled: svcToolbar.panel.serviceOpen
            onClicked: svcAddMenu.visible ? svcAddMenu.close() : svcAddMenu.openAt()

            AppMenu {
                id: svcAddMenu
                anchorItem: svcAddBtn
                alignRight: true

                MenuItemRow {
                    icon: "divider"
                    label: qsTr("Add Divider")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.openDividerDialog("add")
                    }
                }
                MenuItemRow {
                    visible: svcToolbar.panel.stacksActive
                    enabled: svcToolbar.panel.canLinkItems
                    icon: "chain"
                    label: (svcToolbar.panel.selectionLinkableCount === 1
                            && svcToolbar.panel.selectionIsLinked)
                           ? qsTr("Unlink") : qsTr("Play Together")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.linkSelectedItems()
                    }
                }
                MenuRule {}
                MenuItemRow {
                    icon: "close"
                    label: qsTr("Close Service")
                    onTriggered: {
                        svcAddMenu.close()
                        svcToolbar.panel.closeService()
                    }
                }
            }
        }
    }
}
