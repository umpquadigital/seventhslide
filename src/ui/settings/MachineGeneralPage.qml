import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The General page of a signage machine's Edit window (MachineEditDialog): its
// name, and the machine's own SeventhSlide, set out as this computer's is in
// Settings' Updates & Tools. See MachineGeneralState.
ScrollPage {
    id: page

    required property MachineGeneralState dialog

    PageHeader {
        title: qsTr("General")
        text: qsTr("This page holds the machine’s name and how it updates.")
    }

    GroupHeading {
        text: qsTr("Machine")
    }
    GroupList {
        SettingRow {
            label: qsTr("Name")
            hint: page.dialog.found ? "" : qsTr("Set from a computer connected to the machine.")
            DialogField {
                objectName: "machineNameField"
                implicitWidth: Style.fieldLongW
                enabled: page.dialog.found && page.dialog.editable
                text: page.dialog.nameText
                onCommitted: function (v) { page.dialog.setName(v) }
            }
        }
    }

    GroupHeading {
        text: qsTr("Updates")
    }
    GroupList {
        SettingRow {
            label: qsTr("Version")
            Text {
                objectName: "machineVersion"
                text: page.dialog.version.length ? page.dialog.version : qsTr("Not known")
                textFormat: Text.PlainText
                color: Style.textStrong
                font.pixelSize: Style.fontBody
            }
        }
        SettingRow {
            objectName: "machineCheckRow"
            label: qsTr("Check for updates")
            hint: page.dialog.checkState
            hintInk: page.dialog.checkFailed || page.dialog.cannotCheck ? Style.textWarning : Style.textHint
            AppButton {
                objectName: "machineCheckButton"
                label: qsTr("Check now")
                enabled: page.dialog.canCheck
                onClicked: page.dialog.checkNow()
            }
        }
        SettingRow {
            label: qsTr("Update automatically")
            hint: page.dialog.found ? "" : qsTr("Set from a computer connected to the machine.")
            ToggleSwitch {
                objectName: "machineAutoUpdateSwitch"
                enabled: page.dialog.found && page.dialog.editable
                checked: page.dialog.automatic
                onToggled: page.dialog.setAutomatic(!page.dialog.automatic)
            }
        }
        SettingRow {
            objectName: "machineChannelRow"
            label: qsTr("Release channel")
            hint: page.dialog.found ? "" : qsTr("Set from a computer connected to the machine.")
            OptionField {
                objectName: "machineChannelChoice"
                enabled: page.dialog.canSetChannel
                options: [
                    { value: "stable", label: qsTr("Stable") },
                    { value: "beta", label: qsTr("Beta") }
                ]
                value: page.dialog.channel
                emptyText: qsTr("Not known")
                onPicked: function (v) { page.dialog.setChannel(v === "beta") }
            }
        }
        SettingRow {
            visible: page.dialog.found && page.dialog.automatic
            label: qsTr("Install updates")
            OptionField {
                objectName: "updateHoursChoice"
                options: [
                    { value: false, label: qsTr("At any time") },
                    { value: true, label: qsTr("Between") }
                ]
                value: page.dialog.hoursSet
                onPicked: function (v) { page.dialog.chooseHours(v) }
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
                    text: page.dialog.fromText
                    onEdited: function (v) { page.dialog.typedFrom = v }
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
                    text: page.dialog.toText
                    onEdited: function (v) { page.dialog.typedTo = v }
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
        visible: page.dialog.available.length > 0

        GroupRow {
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 6
                spacing: 6
                FormRow {
                    objectName: "machineReleaseRow"
                    label: qsTr("SeventhSlide %1 is available").arg(page.dialog.available)
                    hint: page.dialog.releaseState
                    hintInk: page.dialog.releaseFailed ? Style.textWarning : Style.textHint
                    Row {
                        spacing: 6
                        AppButton {
                            label: qsTr("What’s new")
                            onClicked: Qt.openUrlExternally(page.dialog.session.releaseNotes.pageUrl)
                        }
                        AppButton {
                            objectName: "machineInstallButton"
                            primary: true
                            label: qsTr("Install")
                            enabled: page.dialog.canInstall
                            onClicked: page.dialog.install()
                        }
                    }
                }
                ReleaseNotesWell {
                    objectName: "machineReleaseNotes"
                    notes: page.dialog.session.releaseNotes.notes
                }
            }
        }
    }
}
