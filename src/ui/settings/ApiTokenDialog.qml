pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// New token, from the Remote & API page (``SettingsRemoteState.newTokenAsked``):
// the name of the program that will use it and what it may do. It stays open
// until the token is made (``made``): a name refused is said here.
AppDialog {
    id: card

    required property SettingsRemoteState dialog
    /// Why the last Make was refused.
    property string problem: ""
    /// What a token may be given besides reading, as the store names it.
    readonly property var scopes: [
        { name: "control", label: qsTr("Control"),
          hint: qsTr("Run the show: slides, media, sound, blank and freeze.") },
        { name: "rundown", label: qsTr("Rundown"),
          hint: qsTr("Change services and what is in them.") },
        { name: "library", label: qsTr("Library"),
          hint: qsTr("Make, edit and delete songs and web pages.") },
        { name: "setup", label: qsTr("Setup"),
          hint: qsTr("Turn outputs, their destinations and Live on and off.") }
    ]
    /// The names of those switched on.
    property var granted: []

    /// The token was made: ``secret``, to show once. Only its digest is kept.
    signal made(string secret)

    function toggleScope(name) {
        card.granted = card.granted.includes(name) ? card.granted.filter(n => n !== name)
                                                   : card.granted.concat(name)
    }

    /// Open on a new token, nothing typed or picked.
    function ask() {
        nameField.text = ""
        card.granted = []
        card.problem = ""
        card.open = true
    }

    /// Deferred so it lands after AppDialog's own grab, which runs in the same
    /// frame and would otherwise keep the caret on the card.
    function takeFieldFocus() {
        if (card.open)
            nameField.focusInput()
    }
    onOpenChanged: {
        if (card.open)
            Qt.callLater(card.takeFieldFocus)
    }

    title: qsTr("New token")
    blurb: qsTr("Each program that uses the API gets a token of its own, so it can be revoked on "
                + "its own.")
    acceptLabel: qsTr("Make")
    acceptEnabled: nameField.text.trim().length > 0
    closeOnAccept: false
    cardWidth: Style.modalWideW
    onAccepted: {
        const answer = card.dialog.remote.makeToken(nameField.text, card.granted)
        card.problem = answer.error || ""
        if (answer.secret) {
            card.close()
            card.made(answer.secret)
        }
    }

    FormRow {
        Layout.fillWidth: true
        label: qsTr("Name")
        DialogField {
            id: nameField
            objectName: "tokenName"
            implicitWidth: Style.fieldLongW
            placeholder: qsTr("Captions computer")
            onEdited: function (v) {
                nameField.text = v
                card.problem = ""
            }
            onSubmitted: card.submit()
        }
    }
    FormRow {
        Layout.fillWidth: true
        label: qsTr("Read")
        hint: qsTr("Every token can see the show, the services and the library.")
        ToggleSwitch {
            checked: true
            enabled: false
        }
    }
    Repeater {
        model: card.scopes
        delegate: FormRow {
            id: scopeRow
            required property var modelData
            Layout.fillWidth: true
            label: scopeRow.modelData.label
            hint: scopeRow.modelData.hint
            ToggleSwitch {
                objectName: "tokenScope-" + scopeRow.modelData.name
                checked: card.granted.includes(scopeRow.modelData.name)
                onToggled: card.toggleScope(scopeRow.modelData.name)
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: card.problem.length > 0
        wrapMode: Text.WordWrap
        text: card.problem
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }
}
