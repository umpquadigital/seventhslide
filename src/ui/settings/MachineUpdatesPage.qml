pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The Updates page of a signage machine's Edit window (MachineEditDialog):
// SeventhSlide itself, as Settings' Updates & Tools has it. First the version
// the machine runs, Check for updates (Check Now, and when it last checked),
// Update automatically and when it may; then, apart from them, the newer
// release it found and has not installed, over its notes. Its state and
// actions live on MachineUpdatesState.
ScrollPage {
    id: page

    required property MachineUpdatesState dialog

    PageHeader {
        width: page.columnWidth
        title: qsTr("Updates")
        text: qsTr("The machine updates to the newest SeventhSlide the computers on its network run.")
    }

    GroupHeading {
        text: qsTr("SeventhSlide")
    }
    GroupList {
        width: page.columnWidth

        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Version")
                Text {
                    objectName: "machineVersion"
                    text: page.dialog.version.length ? page.dialog.version : qsTr("Not known")
                    color: Style.textStrong
                    font.pixelSize: Style.fontBody
                }
            }
        }
        GroupRow {
            FormRow {
                objectName: "machineCheckRow"
                Layout.fillWidth: true
                label: qsTr("Check for updates")
                hint: page.dialog.checkState
                hintInk: page.dialog.checkFailed ? Style.textWarning : Style.textHint
                AppButton {
                    objectName: "machineCheckButton"
                    size: "control"
                    label: qsTr("Check Now")
                    enabled: page.dialog.canCheck
                    onClicked: page.dialog.checkNow()
                }
            }
        }
        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Update automatically")
                hint: page.dialog.found ? "" : qsTr("Set from a computer connected to the machine.")
                ToggleSwitch {
                    objectName: "machineAutoUpdateSwitch"
                    enabled: page.dialog.found && page.dialog.editable
                    checked: page.dialog.automatic
                    onToggled: page.dialog.setAutomatic(!page.dialog.automatic)
                }
            }
        }
        SettingRow {
            visible: page.dialog.found && page.dialog.automatic
            label: qsTr("Install updates")
            SegmentedControl {
                objectName: "updateHoursChoice"
                options: [qsTr("At any time"), qsTr("Between")]
                current: page.dialog.hoursSet ? 1 : 0
                onChosen: function (index) { page.dialog.chooseHours(index === 1) }
            }
        }
        SettingRow {
            visible: page.dialog.found && page.dialog.automatic && page.dialog.hoursSet
            label: qsTr("Hours")
            Row {
                spacing: 8
                DialogField {
                    objectName: "updateHoursFrom"
                    implicitWidth: Style.fieldShortW
                    text: page.dialog.draftFrom
                    onEdited: function (v) { page.dialog.typeFrom(v) }
                    onCommitted: page.dialog.keepHours()
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("and")
                    color: Style.textCaption
                    font.pixelSize: Style.fontBody
                }
                DialogField {
                    objectName: "updateHoursTo"
                    implicitWidth: Style.fieldShortW
                    text: page.dialog.draftTo
                    onEdited: function (v) { page.dialog.typeTo(v) }
                    onCommitted: page.dialog.keepHours()
                }
            }
        }
    }

    // The newer release, in a group of its own under the settings.
    Item {
        width: 1
        height: 12
        visible: page.dialog.available.length > 0
    }
    GroupList {
        objectName: "machineRelease"
        width: page.columnWidth
        visible: page.dialog.available.length > 0

        GroupRow {
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 6
                spacing: 6
                FormRow {
                    objectName: "machineReleaseRow"
                    Layout.fillWidth: true
                    label: qsTr("SeventhSlide %1 is available").arg(page.dialog.available)
                    hint: page.dialog.releaseState
                    hintInk: page.dialog.releaseFailed ? Style.textWarning : Style.textHint
                    Row {
                        spacing: 6
                        AppButton {
                            size: "control"
                            label: qsTr("What’s New")
                            onClicked: Qt.openUrlExternally(page.dialog.releaseUrl)
                        }
                        AppButton {
                            objectName: "machineInstallButton"
                            size: "control"
                            primary: true
                            label: qsTr("Install")
                            enabled: page.dialog.canInstall
                            onClicked: page.dialog.install()
                        }
                    }
                }
                ReleaseNotesWell {
                    objectName: "machineReleaseNotes"
                    Layout.fillWidth: true
                    notes: page.dialog.releaseNotes
                }
            }
        }
    }
}
