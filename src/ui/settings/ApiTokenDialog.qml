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
    /// What a token may be given besides reading, which every token may do.
    /// ``name`` is the store's.
    readonly property var scopes: [
        { name: "control", label: qsTr("Control the show") },
        { name: "rundown", label: qsTr("Edit services") },
        { name: "library", label: qsTr("Edit library items") },
        { name: "setup", label: qsTr("Turn outputs on and off") }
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
    acceptLabel: qsTr("Make")
    acceptEnabled: nameField.text.trim().length > 0
    closeOnAccept: false
    onAccepted: {
        const answer = card.dialog.remote.makeToken(nameField.text, card.granted)
        card.problem = answer.error || ""
        if (answer.secret) {
            card.close()
            card.made(answer.secret)
        }
    }

    GroupList {
        Layout.fillWidth: true

        SettingRow {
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
        Repeater {
            model: card.scopes
            delegate: SettingRow {
                id: scopeRow
                required property var modelData
                label: scopeRow.modelData.label
                ToggleSwitch {
                    objectName: "tokenScope-" + scopeRow.modelData.name
                    checked: card.granted.includes(scopeRow.modelData.name)
                    onToggled: card.toggleScope(scopeRow.modelData.name)
                }
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: card.problem.length > 0
        wrapMode: Text.WordWrap
        text: card.problem
        textFormat: Text.PlainText
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }
}
