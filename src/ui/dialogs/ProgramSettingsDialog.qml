import QtQuick
import SeventhSlide

// A signage program's settings, in a WindowShell over Configure Programs: its
// name, the time zone its schedule's times are in, and whether its changes are
// sent to its machines by themselves. Nothing is kept until Save.
ModalWindow {
    id: root
    // Over Configure Programs, which opens it on the program picked there.
    z: Style.sheetZ + 1
    discardName: "programDiscardConfirm"

    required property SessionFacade session
    readonly property ProgramsController programs: root.session.programs

    property string errorText: ""
    property var programId: -1
    property string draftName: ""
    property string draftZone: ""
    property bool draftAutoSend: false
    /// What the program had when the window opened.
    property var saved: ({})

    /// Program ``which``'s settings; ``focusName`` puts the cursor in its
    /// name (a program just made, to be named).
    function openFor(which, focusName) {
        const program = root.programs.program(which)
        if (program.id === undefined)
            return
        root.programId = which
        root.saved = program
        root.draftName = String(program.name)
        root.draftZone = String(program.timeZone)
        root.draftAutoSend = program.autoSend
        root.errorText = ""
        root.open = true
        if (focusName)
            Qt.callLater(nameField.focusInput)
    }

    /// What Save keeps, as ``updateProgram`` takes it.
    function changes() {
        const change = {}
        if (root.draftName.trim() !== String(root.saved.name))
            change.name = root.draftName
        if (root.draftZone !== String(root.saved.timeZone))
            change.timeZone = root.draftZone
        if (root.draftAutoSend !== root.saved.autoSend)
            change.autoSend = root.draftAutoSend
        return change
    }

    function hasChanges() {
        return root.open && Object.keys(root.changes()).length > 0
    }

    function save() {
        if (root.programId < 0)
            return
        if (root.hasChanges()) {
            root.errorText = root.programs.updateProgram(root.programId, root.changes())
            if (root.errorText.length)
                return
        }
        root.close()
    }

    WindowShell {
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Program Settings")
        errorText: root.errorText
        onCanceled: root.cancel()
        onAccepted: root.save()

        ScrollPage {
            id: page

            PageHeader {
                title: qsTr("General")
                text: qsTr("The program’s name, the time zone its schedule’s times are in, "
                           + "wherever its signage machines are, and how its changes reach them.")
            }

            GroupHeading {
                text: qsTr("Program")
            }
            GroupList {
                SettingRow {
                    label: qsTr("Name")
                    DialogField {
                        id: nameField
                        objectName: "programNameField"
                        implicitWidth: Style.fieldLongW
                        text: root.draftName
                        placeholder: qsTr("Program name")
                        onEdited: function (v) { root.draftName = v }
                        onSubmitted: root.save()
                    }
                }
                SettingRow {
                    label: qsTr("Time zone")
                    SearchOptionField {
                        objectName: "programTimeZoneField"
                        searchName: qsTr("Search time zones")
                        noMatchText: qsTr("No time zones match")
                        options: root.programs.timeZones.map(
                            zone => ({ value: zone, label: zone.replace(/_/g, " ") }))
                        value: root.draftZone
                        onPicked: function (zone) { root.draftZone = zone }
                    }
                }
                SettingRow {
                    label: qsTr("Automatically send changes")
                    hint: qsTr("An edit made on any computer goes to every signage machine playing "
                               + "this program.")
                    ToggleSwitch {
                        objectName: "programAutoSendSwitch"
                        checked: root.draftAutoSend
                        onToggled: root.draftAutoSend = !root.draftAutoSend
                    }
                }
            }
        }
    }
}
