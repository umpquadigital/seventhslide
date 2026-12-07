pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// Signage page of Settings: the open library's signage machines in a dark
// well (Name, Sent, State), those connected here first. Over the well, as
// Settings' other tables have them: the search, then Stop and Edit for the
// machine picked; Edit (or a double click) opens it in its own window
// (MachineEditDialog): its destinations, and its updates. Machines are added
// from the Sync page. Its state and actions live on SettingsSignageState; the
// window is the dialog's.
Item {
    id: panel

    required property SettingsSignageState dialog
    /// The Sent and State columns.
    readonly property int columnW: 190

    ColumnLayout {
        anchors.fill: parent
        spacing: 14

        PageHeader {
            Layout.fillWidth: true
            title: qsTr("Signage")
            text: qsTr("The signage machines of this library. Set up each machine’s screens and other "
                       + "destinations once; sending a program picks which of its outputs each one shows.")
        }

        // The search, then Stop and Edit, over the well.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            SearchField {
                id: searchField
                objectName: "machineSearchField"
                Layout.preferredWidth: Style.fieldLongW
                placeholder: qsTr("Search machines")
                text: panel.dialog.search
                onTextChanged: panel.dialog.search = text
                onEscaped: searchField.blur()
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "machineStopButton"
                size: "control"
                Accessible.name: qsTr("Stop Program")
                iconSource: Icons.url("displayOff", ink)
                enabled: panel.dialog.canStop
                onClicked: panel.dialog.stop()
            }
            AppButton {
                objectName: "machineEditButton"
                size: "control"
                Accessible.name: qsTr("Edit")
                iconSource: Icons.url("edit", ink)
                enabled: panel.dialog.editable && panel.dialog.machine !== null
                onClicked: panel.dialog.edit()
            }
        }

        ListWell {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: -4

            WellPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                showHeader: false

                TableHeaderBar {
                    rightInset: Style.scrollGutter(machineList)
                    TableColumnHead {
                        Layout.fillWidth: true
                        label: qsTr("Name")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: panel.columnW
                        label: qsTr("Sent")
                    }
                    TableGroove {}
                    TableColumnHead {
                        Layout.preferredWidth: panel.columnW + 6
                        label: qsTr("State")
                    }
                }

                ListView {
                    id: machineList
                    objectName: "machineList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.rightMargin: Style.scrollGap
                    topMargin: 6
                    bottomMargin: 6
                    leftMargin: 6
                    rightMargin: Style.scrollGutter(machineList)
                    spacing: 3
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: panel.dialog.machineRows
                    ScrollBar.vertical: AppScrollBar {}

                    delegate: TableRow {
                        id: machineRow
                        required property var modelData
                        width: machineList.width - machineList.leftMargin - machineList.rightMargin
                        selected: panel.dialog.selectedMachine === machineRow.modelData.machine
                        onClicked: panel.dialog.pick(machineRow.modelData.machine)
                        onDoubleClicked: {
                            panel.dialog.pick(machineRow.modelData.machine)
                            if (panel.dialog.editable)
                                panel.dialog.edit()
                        }

                        TableTextCell {
                            Layout.fillWidth: true
                            text: String(machineRow.modelData.name)
                        }
                        TableGroove {}
                        TableTextCell {
                            Layout.preferredWidth: panel.columnW
                            text: panel.dialog.playsText(machineRow.modelData)
                        }
                        TableGroove {}
                        TableTextCell {
                            Layout.preferredWidth: panel.columnW
                            text: panel.dialog.stateText(machineRow.modelData)
                        }
                    }

                    EmptyListNote {
                        visible: machineList.count === 0
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 14
                        title: panel.dialog.searching ? qsTr("No matches") : qsTr("No signage machines yet")
                        hint: panel.dialog.searching
                              ? qsTr("Nothing found for “%1”.").arg(panel.dialog.search.trim())
                              : qsTr("Add one on this network from Sync, with Add a Signage Machine….")
                    }
                }
            }
        }

        // What is wrong with the machine picked, in full.
        Text {
            objectName: "machineProblem"
            Layout.fillWidth: true
            visible: text.length > 0
            text: panel.dialog.machine ? String(panel.dialog.machine.problem) : ""
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            color: Style.textWarning
            font.pixelSize: Style.fontSmall
        }
    }
}
