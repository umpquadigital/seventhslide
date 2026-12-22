import QtQuick
import QtQuick.Layouts
import SeventhSlide

// New token, from the Remote & API page (``SettingsRemoteState.newTokenAsked``):
// the name of the program that will use it and what it may do; then the token
// made, shown this once to copy into that program. Only its digest is kept,
// so once the card closes the token is nowhere on this computer, this card
// included.
AppDialog {
    id: card

    required property SettingsRemoteState dialog
    /// The token made, while it shows; "" while one is asked for.
    property string secret: ""
    /// Why the last Make was refused.
    property string problem: ""

    /// Open on a new token, nothing typed or picked.
    function ask() {
        nameField.text = ""
        control.checked = false
        rundown.checked = false
        library.checked = false
        setup.checked = false
        card.secret = ""
        card.problem = ""
        card.open = true
    }

    /// Deferred so it lands after AppDialog's own grab, which runs in the same
    /// frame and would otherwise keep the caret on the card.
    function takeFieldFocus() {
        if (card.open && !card.secret.length)
            nameField.focusInput()
    }
    onOpenChanged: {
        if (card.open)
            Qt.callLater(card.takeFieldFocus)
    }

    title: card.secret.length ? qsTr("Copy the token") : qsTr("New token")
    blurb: card.secret.length
           ? qsTr("Copy it now: it is not shown again. Give it to the program that will use the API.")
           : qsTr("Each program that uses the API gets a token of its own, so it can be revoked on "
                  + "its own.")
    acceptLabel: qsTr("Make")
    acceptEnabled: nameField.text.trim().length > 0
    // Made, it shows the token in place of the form, with Close alone.
    closeOnAccept: false
    acknowledge: card.secret.length > 0
    cardWidth: Style.modalWideW
    onAccepted: {
        const made = card.dialog.makeToken(nameField.text, control.checked, rundown.checked,
                                           library.checked, setup.checked)
        card.problem = made.error || ""
        card.secret = made.secret || ""
    }
    onClosed: card.secret = ""

    FormRow {
        Layout.fillWidth: true
        visible: !card.secret.length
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
        visible: !card.secret.length
        label: qsTr("Read")
        hint: qsTr("See the show, the services and the library. Every token may.")
        ToggleSwitch {
            checked: true
            enabled: false
        }
    }
    FormRow {
        Layout.fillWidth: true
        visible: !card.secret.length
        label: qsTr("Control")
        hint: qsTr("Run the show: slides, media, sound, blank and freeze.")
        ToggleSwitch {
            id: control
            onToggled: control.checked = !control.checked
        }
    }
    FormRow {
        Layout.fillWidth: true
        visible: !card.secret.length
        label: qsTr("Rundown")
        hint: qsTr("Change services and what is in them.")
        ToggleSwitch {
            id: rundown
            onToggled: rundown.checked = !rundown.checked
        }
    }
    FormRow {
        Layout.fillWidth: true
        visible: !card.secret.length
        label: qsTr("Library")
        hint: qsTr("Make, edit and delete songs.")
        ToggleSwitch {
            id: library
            objectName: "tokenLibrary"
            onToggled: library.checked = !library.checked
        }
    }
    FormRow {
        Layout.fillWidth: true
        visible: !card.secret.length
        label: qsTr("Setup")
        hint: qsTr("Turn outputs, their destinations and Live on and off.")
        ToggleSwitch {
            id: setup
            objectName: "tokenSetup"
            onToggled: setup.checked = !setup.checked
        }
    }
    Text {
        Layout.fillWidth: true
        visible: card.problem.length > 0 && !card.secret.length
        wrapMode: Text.WordWrap
        text: card.problem
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }

    // The token, as the codes the Sync page shows once are.
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: secretText.implicitHeight + 16
        visible: card.secret.length > 0
        radius: Style.radiusSmall
        color: Style.dialogField
        border.color: Style.dialogControlBorder
        TextEdit {
            id: secretText
            anchors.fill: parent
            anchors.margins: 8
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            text: card.secret
            color: Style.text
            font.family: Platform.monoFamily
            font.pixelSize: Style.fontBody
        }
    }
    AppButton {
        Layout.alignment: Qt.AlignRight
        visible: card.secret.length > 0
        size: "control"
        label: qsTr("Copy")
        iconSource: Icons.url("copy", Style.textSoft, 2)
        onClicked: Clipboard.setText(card.secret)
    }
}
