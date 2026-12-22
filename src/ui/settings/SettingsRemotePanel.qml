pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Remote & API page of Settings: the API on or off, its status and port; the
// web remote, which the API serves, on or off, how a phone connects (address,
// QR code) and its PIN; and the tokens programs use the API with. Its state
// lives on SettingsRemoteState; the switches, PIN and port are saved with the
// dialog, and a token is made or revoked at once.
ScrollPage {
    id: panel

    required property SettingsRemoteState dialog
    readonly property RemoteController remote: panel.dialog.remote
    readonly property bool running: panel.dialog.remoteAvailable && panel.remote.running
    /// The tokens table's Access, Made and Last used columns.
    readonly property int accessW: 130
    readonly property int madeW: 90
    readonly property int usedW: 140

    PageHeader {
        width: panel.columnWidth
        title: qsTr("Remote & API")
        text: qsTr("The API lets other programs on your network run the show, each with a token "
                   + "you make here. The web remote runs the slides from a phone or tablet on the "
                   + "same Wi-Fi as this computer.")
    }

    GroupHeading {
        text: qsTr("API")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Enabled")
            ToggleSwitch {
                checked: panel.dialog.remoteOn
                onToggled: panel.dialog.remoteOn = !panel.dialog.remoteOn
            }
        }

        GroupRow {
            Text {
                Layout.fillWidth: true
                text: qsTr("Status")
                color: Style.text
                font.pixelSize: Style.fontBody
            }
            Rectangle {
                implicitWidth: 8
                implicitHeight: 8
                radius: 4
                color: panel.running ? Style.runningDot
                     : (panel.dialog.remoteAvailable && panel.remote.lastError.length
                        ? Style.textDanger : Style.textFaint)
            }
            Text {
                Layout.maximumWidth: 300
                elide: Text.ElideRight
                color: Style.textStrong
                font.pixelSize: Style.fontBody
                text: {
                    if (!panel.dialog.remoteAvailable)
                        return qsTr("Unavailable in this build")
                    if (panel.remote.running)
                        return qsTr("Running")
                    if (panel.remote.lastError.length)
                        return panel.remote.lastError
                    return panel.dialog.remoteOn ? qsTr("Starts when you save")
                                                 : qsTr("Off")
                }
            }
        }

        SettingRow {
            label: qsTr("Port")
            DialogField {
                implicitWidth: Style.fieldShortW
                text: String(panel.dialog.remotePort)
                onEdited: function (v) {
                    // Out of range (or not a number) is the default, as saving makes it.
                    panel.dialog.remotePort = panel.dialog.session.normalizeRemotePort(parseInt(v, 10) || 0)
                }
            }
        }
    }
    Text {
        width: panel.columnWidth
        topPadding: 12
        wrapMode: Text.WordWrap
        text: qsTr("The API is served over plain HTTP on your local network. A program uses it with "
                   + "a token, and the web remote with the PIN, if one is set. Neither encrypts "
                   + "anything.")
        color: Style.noteInk
        font.pixelSize: Style.fontSmall
    }

    GroupHeading {
        text: qsTr("Web remote")
    }
    GroupList {
        width: panel.columnWidth

        // Off and still while the API is off, which serves it; its own
        // value is kept for when the API is on again.
        SettingRow {
            label: qsTr("Enabled")
            hint: panel.dialog.remoteOn ? "" : qsTr("Turn the API on to use the web remote.")
            ToggleSwitch {
                objectName: "webRemoteSwitch"
                enabled: panel.dialog.remoteOn
                checked: panel.dialog.remoteOn && panel.dialog.webRemoteOn
                onToggled: panel.dialog.webRemoteOn = !panel.dialog.webRemoteOn
            }
        }

        SettingRow {
            visible: panel.dialog.address.length > 0
            label: qsTr("Address")
            Row {
                spacing: 6
                // The address, or a choice of them on a computer on more
                // than one network.
                DropdownField {
                    id: addressField
                    readonly property bool several: panel.dialog.addresses.length > 1
                    width: Style.fieldLongW
                    text: panel.dialog.address
                    textColor: Style.linkInk
                    mono: true
                    pickable: addressField.several
                    open: addressMenu.visible
                    onClicked: addressMenu.toggle()
                    AppMenu {
                        id: addressMenu
                        anchorItem: addressField
                        minWidth: addressField.width
                        Repeater {
                            model: panel.dialog.addresses
                            delegate: MenuItemRow {
                                required property string modelData
                                required property int index
                                checkable: true
                                checked: modelData === panel.dialog.address
                                label: modelData
                                onTriggered: {
                                    panel.dialog.addressIndex = index
                                    addressMenu.close()
                                }
                            }
                        }
                    }
                }
                IconToolButton {
                    hint: qsTr("Copy the address")
                    size: "control"
                    icon: "copy"
                    onClicked: Clipboard.setText(panel.dialog.address)
                }
            }
        }

        GroupRow {
            visible: panel.dialog.address.length > 0
            Text {
                Layout.fillWidth: true
                text: qsTr("QR code")
                color: Style.text
                font.pixelSize: Style.fontBody
            }
            QrImage {
                id: qr
                text: panel.dialog.address
                maxSide: 112
                Layout.preferredWidth: qr.side
                Layout.preferredHeight: qr.side
                Layout.topMargin: 2
                Layout.bottomMargin: 2
            }
        }

        GroupRow {
            visible: panel.dialog.address.length === 0
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Style.textCaption
                font.pixelSize: Style.fontBody
                text: panel.dialog.remoteAvailable && panel.dialog.remoteOn && panel.dialog.webRemoteOn
                      && !panel.remote.lastError.length
                      ? qsTr("The address and QR code show here once you save and the web remote is running.")
                      : qsTr("Turn the API and the web remote on and save to get an address for your phone.")
            }
        }

        SettingRow {
            label: qsTr("PIN")
            hint: qsTr("Six digits or more. Leave blank for none.")
            DialogField {
                objectName: "remotePin"
                implicitWidth: Style.fieldShortW
                text: panel.dialog.remotePin
                password: true
                onEdited: function (v) { panel.dialog.remotePin = v }
            }
        }
    }

    // The tokens, in a well as the lists on the other pages are: each one's
    // name, what it may do, and when it was made and last used. Over it:
    // revoking the one picked, and making another.
    GroupHeading {
        text: qsTr("API tokens")
        tools: [
            AppButton {
                visible: panel.dialog.remoteAvailable
                hint: qsTr("Revoke")
                size: "control"
                iconSource: Icons.url("trash", ink)
                enabled: panel.dialog.canRevokeSelected
                onClicked: panel.dialog.revokeSelected()
            },
            AppButton {
                visible: panel.dialog.remoteAvailable
                size: "control"
                primary: true
                label: qsTr("New token")
                iconSource: Icons.url("plus", ink)
                enabled: !panel.dialog.tokensHeld.length
                onClicked: panel.dialog.newTokenAsked()
            }
        ]
    }
    ListWell {
        visible: panel.dialog.remoteAvailable
        width: panel.columnWidth
        height: tokensPane.implicitHeight + 2

        WellPane {
            id: tokensPane
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            TableHeaderBar {
                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Name")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: panel.accessW
                    label: qsTr("Access")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: panel.madeW
                    label: qsTr("Made")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: panel.usedW + 6
                    label: qsTr("Last used")
                }
            }

            // Inset and apart, as a well's list rows are.
            Column {
                id: tokenRows
                Layout.fillWidth: true
                padding: 6
                spacing: 3

                Repeater {
                    model: panel.dialog.tokens
                    delegate: TableRow {
                        id: tokenRow
                        required property var modelData
                        width: tokenRows.width - tokenRows.leftPadding - tokenRows.rightPadding
                        implicitHeight: Style.groupRowH
                        selected: panel.dialog.selectedTokenId === tokenRow.modelData.id
                        onClicked: panel.dialog.selectedTokenId = tokenRow.modelData.id

                        TableTextCell {
                            Layout.fillWidth: true
                            text: tokenRow.modelData.name
                            ink: Style.textBright
                            bold: true
                        }
                        TableGroove {}
                        TableTextCell {
                            Layout.preferredWidth: panel.accessW
                            text: tokenRow.modelData.access
                            ink: Style.textSoft
                        }
                        TableGroove {}
                        TableTextCell {
                            Layout.preferredWidth: panel.madeW
                            text: DateText.dayText(tokenRow.modelData.made)
                            ink: Style.textSoft
                        }
                        TableGroove {}
                        TableTextCell {
                            Layout.preferredWidth: panel.usedW
                            text: tokenRow.modelData.lastUsed ? DateText.momentText(tokenRow.modelData.lastUsed)
                                                              : qsTr("Never")
                            ink: tokenRow.modelData.lastUsed ? Style.textSoft : Style.textCaption
                        }
                    }
                }

                EmptyListNote {
                    visible: panel.dialog.tokens.length === 0
                    width: tokenRows.width - tokenRows.leftPadding - tokenRows.rightPadding
                    topPadding: 14
                    bottomPadding: 14
                    title: qsTr("No tokens")
                    hint: qsTr("Use New token to make one for each program that will use the API.")
                }
            }
        }
    }
    Text {
        width: panel.columnWidth
        topPadding: 12
        wrapMode: Text.WordWrap
        text: !panel.dialog.remoteAvailable
              ? qsTr("This build of SeventhSlide has no API, so it has no tokens.")
              : qsTr("Tokens work while the API is on. Making or revoking one takes effect at once, "
                     + "not when you save.")
        color: Style.noteInk
        font.pixelSize: Style.fontSmall
    }
    // Why none can be made or revoked now.
    Text {
        visible: panel.dialog.tokensHeld.length > 0
        width: panel.columnWidth
        topPadding: 6
        wrapMode: Text.WordWrap
        text: panel.dialog.tokensHeld
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }
}
