pragma ComponentBehavior: Bound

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

    /// A button the keyboard reaches (Tab, then Space or Enter): the machine
    /// may have no mouse.
    component StatusButton: AppButton {
        id: button
        activeFocusOnTab: true
        Keys.onSpacePressed: button.press()
        Keys.onReturnPressed: button.press()
        Keys.onEnterPressed: button.press()

        function press() {
            if (button.enabled)
                button.clicked()
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -2
            visible: button.activeFocus
            color: "transparent"
            radius: Style.radiusSmall + 2
            border.color: Style.focusEdge
        }
    }

    /// Do what was asked again.
    function confirm() {
        const asked = screen.confirming
        screen.confirming = null
        if (!asked)
            return
        if (asked.kind === "leave")
            screen.said(screen.machine.leave())
        else
            screen.said(screen.machine.restart())
    }

    function said(error) {
        screen.errorText = error
    }

    Column {
        anchors.centerIn: parent
        width: Math.min(640, parent.width - 48)
        spacing: 12

        Text {
            width: parent.width
            text: screen.machine.name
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
                        .arg(new Date(screen.machine.playing.receivedAt)
                                 .toLocaleString(Qt.locale(), Locale.ShortFormat))
                  : qsTr("Plays nothing")
            color: Style.text
            font.pixelSize: Style.fontUi
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "problemText"
            width: parent.width
            visible: text.length > 0
            text: screen.machine.problem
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
            StatusButton {
                id: pinButton
                objectName: "pinButton"
                primary: true
                label: screen.machine.hasPin ? qsTr("Unlock") : qsTr("Set PIN")
                onClicked: {
                    if (screen.machine.hasPin)
                        screen.said(screen.machine.unlock(screen.pin))
                    else
                        screen.said(screen.machine.setPin(screen.pin))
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
                        color: Style.textBright
                        font.pixelSize: Style.fontUi
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: screen.machine.library.removed
                              ? qsTr("It was removed from this library. Leave it, to be linked again.")
                              : screen.machine.library.connected && screen.machine.library.connected.length
                              ? qsTr("Connected to %1").arg(screen.machine.library.connected.join(", "))
                              : qsTr("No computer of it is connected")
                        color: Style.textCaption
                        font.pixelSize: Style.fontBody
                        elide: Text.ElideRight
                    }
                }
                StatusButton {
                    objectName: "leaveButton"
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
                text: qsTr("This Machine")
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
                StatusButton {
                    label: qsTr("Rename")
                    enabled: screen.draftName.trim().length > 0 && screen.draftName !== screen.machine.name
                    onClicked: screen.said(screen.machine.rename(screen.draftName))
                }
            }
            Row {
                spacing: 8
                StatusButton {
                    label: qsTr("New PIN")
                    enabled: screen.pin.length > 0
                    onClicked: {
                        screen.said(screen.machine.setPin(screen.pin))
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
                StatusButton {
                    label: qsTr("Restart…")
                    onClicked: screen.confirming = { kind: "restart" }
                }
            }

            // Asked again before it is done.
            Row {
                spacing: 8
                visible: screen.confirming !== null
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 420
                    text: !screen.confirming ? ""
                          : screen.confirming.kind === "leave"
                            ? qsTr("Leave “%1”? It plays nothing of it from then on.").arg(screen.confirming.name)
                            : qsTr("Restart the machine? Its screens are dark for a moment.")
                    color: Style.textStrong
                    font.pixelSize: Style.fontUi
                    wrapMode: Text.Wrap
                }
                StatusButton {
                    objectName: "confirmButton"
                    danger: true
                    label: screen.confirming && screen.confirming.kind === "leave" ? qsTr("Leave") : qsTr("Restart")
                    onClicked: screen.confirm()
                }
                StatusButton {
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
        StatusButton {
            objectName: "closeStatusButton"
            label: qsTr("Close")
            onClicked: screen.closeAsked()
        }
    }
}
