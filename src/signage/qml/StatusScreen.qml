import QtQuick
import SeventhSlide

// A signage machine's status screen (Ctrl+Alt+S): what it plays and who sent
// it, what went wrong, and how its updates stand, for anyone to see; then its
// library and who of it is connected. Its controls (renaming it, leaving its
// library, restarting) wait for its PIN; with none set, it asks for one first.
// Leaving and restarting are asked again before they are done.
Rectangle {
    id: screen

    required property MachineController machine
    property string errorText: ""
    property string pin: ""
    property string draftName: ""
    /// What waits to be asked again: ``{kind: "leave", name}`` or
    /// ``{kind: "restart"}``; null for nothing.
    property var confirming: null

    /// Close the screen, locking its controls.
    signal closeAsked()

    color: Style.panelBg

    Connections {
        target: screen.machine
        function onLockChanged() {
            if (screen.machine.unlocked)
                nameField.focusInput()
            else
                screen.reset()
        }
    }

    /// As it is each time it opens, and as its controls lock: nothing typed,
    /// said or waiting.
    function reset() {
        screen.errorText = ""
        screen.pin = ""
        screen.confirming = null
        screen.draftName = screen.machine.name
        pinField.focusInput()
    }

    /// Do what was asked again.
    function confirm() {
        const asked = screen.confirming
        screen.confirming = null
        if (!asked)
            return
        if (asked.kind === "leave")
            screen.errorText = screen.machine.leave()
        else
            screen.errorText = screen.machine.restart()
    }

    Column {
        anchors.centerIn: parent
        width: Math.min(640, parent.width - 48)
        spacing: 12

        // Names come from other computers too: shown as they are.
        Text {
            objectName: "machineName"
            width: parent.width
            text: screen.machine.name
            textFormat: Text.PlainText
            color: Style.textStrong
            font.pixelSize: 24
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        // What it plays, and what went wrong: for anyone to see.
        Text {
            objectName: "playingText"
            width: parent.width
            text: screen.machine.playing.name
                  ? qsTr("Plays “%1”, sent by %2 on %3")
                        .arg(screen.machine.playing.name)
                        .arg(screen.machine.playing.fromName)
                        .arg(DateText.momentText(screen.machine.playing.receivedAt))
                  : qsTr("Plays nothing")
            textFormat: Text.PlainText
            color: Style.text
            font.pixelSize: Style.fontUi
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "problemText"
            width: parent.width
            visible: text.length > 0
            text: screen.machine.problem
            textFormat: Text.PlainText
            color: Style.textWarning
            font.pixelSize: Style.fontBody
            wrapMode: Text.Wrap
        }

        Text {
            objectName: "updateText"
            width: parent.width
            text: qsTr("SeventhSlide %1. %2").arg(screen.machine.app).arg(screen.machine.update)
            color: Style.textCaption
            font.pixelSize: Style.fontBody
            wrapMode: Text.Wrap
        }

        // The PIN: set first, then asked.
        Column {
            width: parent.width
            spacing: 10
            visible: !screen.machine.unlocked

            Text {
                width: parent.width
                text: screen.machine.hasPin ? qsTr("Give this machine's PIN to change it.")
                                            : qsTr("Choose a PIN for this machine: its controls ask for it.")
                color: Style.text
                font.pixelSize: Style.fontUi
                wrapMode: Text.Wrap
            }
            DialogField {
                id: pinField
                objectName: "pinField"
                implicitWidth: Style.fieldLongW
                password: true
                text: screen.pin
                placeholder: qsTr("PIN")
                onEdited: function (v) { screen.pin = v }
                onSubmitted: pinButton.clicked()
            }
            AppButton {
                id: pinButton
                objectName: "pinButton"
                size: "standard"
                primary: true
                label: screen.machine.hasPin ? qsTr("Unlock") : qsTr("Set PIN")
                onClicked: {
                    if (screen.machine.hasPin)
                        screen.errorText = screen.machine.unlock(screen.pin)
                    else
                        screen.errorText = screen.machine.setPin(screen.pin)
                    screen.pin = ""
                }
            }
        }

        // The controls.
        Column {
            width: parent.width
            spacing: 10
            visible: screen.machine.unlocked

            GroupHeading {
                text: qsTr("Library")
            }
            Row {
                visible: screen.machine.joined
                spacing: 12

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 420
                    Text {
                        objectName: "libraryName"
                        width: parent.width
                        text: screen.machine.library.name || screen.machine.library.uid || ""
                        textFormat: Text.PlainText
                        color: Style.textBright
                        font.pixelSize: Style.fontUi
                        elide: Text.ElideRight
                    }
                    Text {
                        objectName: "connectedText"
                        width: parent.width
                        text: screen.machine.library.removed
                              ? qsTr("It was removed from this library. Leave it, to be linked again.")
                              : screen.machine.library.connected && screen.machine.library.connected.length
                              ? qsTr("Connected to %1").arg(screen.machine.library.connected.join(", "))
                              : qsTr("No computer of it is connected")
                        textFormat: Text.PlainText
                        color: Style.textCaption
                        font.pixelSize: Style.fontBody
                        elide: Text.ElideRight
                    }
                }
                AppButton {
                    objectName: "leaveButton"
                    size: "standard"
                    anchors.verticalCenter: parent.verticalCenter
                    label: qsTr("Leave…")
                    onClicked: screen.confirming = {
                        kind: "leave",
                        name: screen.machine.library.name || screen.machine.library.uid
                    }
                }
            }
            Text {
                visible: !screen.machine.joined
                text: qsTr("It belongs to no library.")
                color: Style.textCaption
                font.pixelSize: Style.fontBody
            }

            GroupHeading {
                text: qsTr("This machine")
            }
            Row {
                spacing: 8
                DialogField {
                    id: nameField
                    objectName: "nameField"
                    implicitWidth: 420
                    text: screen.draftName
                    placeholder: qsTr("Name")
                    onEdited: function (v) { screen.draftName = v }
                }
                AppButton {
                    size: "standard"
                    label: qsTr("Rename")
                    enabled: screen.draftName.trim().length > 0 && screen.draftName !== screen.machine.name
                    onClicked: screen.errorText = screen.machine.rename(screen.draftName)
                }
            }
            Row {
                spacing: 8
                AppButton {
                    size: "standard"
                    label: qsTr("New PIN")
                    enabled: screen.pin.length > 0
                    onClicked: {
                        screen.errorText = screen.machine.setPin(screen.pin)
                        screen.pin = ""
                    }
                }
                DialogField {
                    implicitWidth: Style.fieldLongW
                    password: true
                    text: screen.pin
                    placeholder: qsTr("New PIN")
                    onEdited: function (v) { screen.pin = v }
                }
                AppButton {
                    size: "standard"
                    label: qsTr("Restart…")
                    onClicked: screen.confirming = { kind: "restart" }
                }
            }

            // Asked again before it is done.
            Row {
                spacing: 8
                visible: screen.confirming !== null
                Text {
                    objectName: "confirmText"
                    anchors.verticalCenter: parent.verticalCenter
                    width: 420
                    text: !screen.confirming ? ""
                          : screen.confirming.kind === "leave"
                            ? qsTr("Leave “%1”? It plays nothing of it from then on.").arg(screen.confirming.name)
                            : qsTr("Restart the machine? Its screens are dark for a moment.")
                    textFormat: Text.PlainText
                    color: Style.textStrong
                    font.pixelSize: Style.fontUi
                    wrapMode: Text.Wrap
                }
                AppButton {
                    objectName: "confirmButton"
                    size: "standard"
                    danger: true
                    label: screen.confirming && screen.confirming.kind === "leave" ? qsTr("Leave") : qsTr("Restart")
                    onClicked: screen.confirm()
                }
                AppButton {
                    size: "standard"
                    label: qsTr("Cancel")
                    onClicked: screen.confirming = null
                }
            }
        }

        Text {
            width: parent.width
            visible: screen.errorText.length > 0
            text: screen.errorText
            color: Style.textDanger
            font.pixelSize: Style.fontBody
            wrapMode: Text.Wrap
        }
        AppButton {
            objectName: "closeStatusButton"
            size: "standard"
            label: qsTr("Close")
            onClicked: screen.closeAsked()
        }
    }
}
