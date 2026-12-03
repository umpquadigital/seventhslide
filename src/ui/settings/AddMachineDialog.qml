pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Add a signage machine (the Sync page's): one on this network added to the
// open library. Picked, the machine shows a code, typed here with the
// library's admin password (``sync.pairing``). Or an invite made for one
// elsewhere, given it in a terminal (``inviteAsked``).
//
// It stays open until the machine has joined: a wrong code or password is
// said here, and typed again. Closed before, what the one being added came to
// is ``failed`` (it was not) or ``added``.
AppDialog {
    id: dialog

    required property SyncController sync
    readonly property SignagePairing pairing: dialog.sync ? dialog.sync.pairing : null
    readonly property var machines: dialog.pairing ? dialog.pairing.machines : []

    /// ``name`` joined the library.
    signal added(string name)
    /// The one being added as the window closed was not: ``error``.
    signal failed(string error)
    /// An invite for a signage machine was asked for instead.
    signal inviteAsked()

    /// The machine picked: its key's fingerprint.
    property string picked: ""
    property string code: ""
    property string password: ""
    property string error: ""
    /// The machine picked, while it waits to be added.
    readonly property var pickedRow: dialog.machines.find(m => m.machine === dialog.picked) || null
    readonly property bool showing: dialog.pickedRow !== null && dialog.pickedRow.showing
    readonly property bool adding: !!dialog.pairing && dialog.pairing.adding

    function pick(machine) {
        dialog.picked = machine
        dialog.code = ""
        dialog.error = dialog.pairing.show(machine)
    }

    title: qsTr("Add a signage machine")
    blurb: qsTr("Signage machines on this network that belong to no library. Pick one: it shows a code. "
                + "Type the code here, with the library’s admin password.")
    danger: false
    closeOnAccept: false
    acceptLabel: dialog.adding ? qsTr("Adding…") : qsTr("Add")
    acceptEnabled: dialog.showing && !dialog.adding && dialog.code.length > 0 && dialog.password.length > 0
    otherLabel: qsTr("Make an Invite Instead…")
    onOpenChanged: {
        dialog.picked = ""
        dialog.code = ""
        // No password is left in its field once the window closes.
        dialog.password = ""
        dialog.error = ""
        if (!dialog.pairing)
            return
        if (dialog.open)
            dialog.pairing.look()
        else
            dialog.pairing.stop()
    }
    onAccepted: dialog.error = dialog.pairing.add(dialog.picked, dialog.code, dialog.password)
    onOtherChosen: dialog.inviteAsked()

    Connections {
        target: dialog.pairing
        function onEnded(name, error) {
            if (!error.length) {
                dialog.close()
                dialog.added(name)
            } else if (dialog.open) {
                dialog.error = error
            } else {
                dialog.failed(name.length ? qsTr("%1 was not added: %2").arg(name).arg(error)
                                          : qsTr("The signage machine was not added: %1").arg(error))
            }
        }
        function onRefused(machine, why) {
            if (machine === dialog.picked)
                dialog.error = why
        }
    }

    Repeater {
        model: dialog.machines
        delegate: AppButton {
            id: choice
            required property var modelData
            Layout.fillWidth: true
            label: choice.modelData.name
            primary: dialog.picked === choice.modelData.machine
            enabled: !dialog.adding
            onClicked: dialog.pick(choice.modelData.machine)
        }
    }
    Text {
        Layout.fillWidth: true
        visible: dialog.machines.length === 0
        wrapMode: Text.WordWrap
        text: qsTr("Looking for signage machines on this network that belong to no library…")
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
    }
    DialogField {
        objectName: "pairingCodeField"
        Layout.fillWidth: true
        visible: dialog.showing
        text: dialog.code
        placeholder: qsTr("The code the machine shows")
        // It may be typed as it reads, in two halves.
        maximumLength: 7
        inputMethodHints: Qt.ImhDigitsOnly
        validator: RegularExpressionValidator { regularExpression: /[0-9 ]*/ }
        onEdited: function (v) {
            dialog.code = v
            dialog.error = ""
        }
        onSubmitted: dialog.submit()
    }
    DialogField {
        objectName: "pairingPasswordField"
        Layout.fillWidth: true
        visible: dialog.showing
        password: true
        text: dialog.password
        placeholder: qsTr("The library’s admin password")
        onEdited: function (v) {
            dialog.password = v
            dialog.error = ""
        }
        onSubmitted: dialog.submit()
    }
    Text {
        objectName: "pairingError"
        Layout.fillWidth: true
        visible: dialog.error.length > 0
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        text: dialog.error
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }
}
