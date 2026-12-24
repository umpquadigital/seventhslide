pragma ComponentBehavior: Bound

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
    readonly property ProgramsController programs: root.session ? root.session.programs : null

    property string errorText: ""
    property var programId: -1
    property string draftName: ""
    property string draftZone: ""
    property bool draftAutoSend: false
    /// What the program had when the window opened.
    property var saved: ({})

    /// The window closed, saved or not.
    signal closed()

    /// Program ``which``'s settings; ``focusName`` puts the cursor in its
    /// name (a program just made, to be named).
    function openFor(which, focusName) {
        if (!root.programs)
            return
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
        root.forceActiveFocus()
        if (focusName)
            Qt.callLater(nameField.focusInput)
    }

    function close() {
        const was = root.open
        root.open = false
        root.errorText = ""
        root.programId = -1
        if (was)
            root.closed()
    }

    function hasChanges() {
        return root.open && (root.draftName.trim() !== String(root.saved.name)
                             || root.draftZone !== String(root.saved.timeZone)
                             || root.draftAutoSend !== root.saved.autoSend)
    }

    function save() {
        if (!root.programs || root.programId < 0)
            return
        let err = ""
        if (root.draftName.trim() !== String(root.saved.name))
            err = root.programs.renameProgram(root.programId, root.draftName)
        if (!err.length && root.draftZone !== String(root.saved.timeZone))
            err = root.programs.setTimeZone(root.programId, root.draftZone)
        if (!err.length && root.draftAutoSend !== root.saved.autoSend)
            err = root.programs.setAutoSend(root.programId, root.draftAutoSend)
        if (err.length) {
            root.errorText = err
            return
        }
        root.close()
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Program Settings")
        errorText: root.errorText
        onCanceled: root.cancel()
        onAccepted: root.save()

        ScrollPage {
            id: page
            anchors.fill: parent

            PageHeader {
                width: page.columnWidth
                title: qsTr("General")
                text: qsTr("The program’s name, the time zone its schedule’s times are in, "
                           + "wherever its signage machines are, and how its changes reach them.")
            }

            GroupHeading {
                text: qsTr("Program")
            }
            GroupList {
                width: page.columnWidth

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
                        options: (root.programs ? root.programs.timeZones : []).map(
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
