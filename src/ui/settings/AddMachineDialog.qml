pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// Add a signage machine (the Sync page's): one on this network added to the
// open library. The machines waiting are a table (name, address, version);
// picked, one shows a code, typed here with the library's admin password
// (``sync.pairing``). Or an invite made for one elsewhere, given it in a
// terminal (``inviteAsked``).
//
// It stays open until the machine has joined: a wrong password is said here,
// and typed again; a wrong code is said, and the machine shows it no more:
// picked again, it shows a new one. While it shows one, this computer's key,
// which the screen names too. Closed before, what the one being added came to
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

    /// Six rows tall, under the columns' bar, whether there are more or fewer.
    readonly property int wellHeight: machineHeader.implicitHeight + 6 * Style.listRowH + 5 * machineList.spacing
                                      + machineList.topMargin + machineList.bottomMargin + 2 * machineWell.edge
    readonly property int addressW: 120
    readonly property int versionW: 110

    /// Pick ``machine``: it shows a code, and the code typed for the one
    /// picked before is cleared; the password, the library's, stays. Picked
    /// again while it shows its code, nothing changes; once it shows it no
    /// more, it is asked again.
    function pick(machine) {
        if (machine === dialog.picked && dialog.showing)
            return
        dialog.picked = machine
        dialog.code = ""
        dialog.error = dialog.pairing.show(machine)
    }

    title: qsTr("Add a signage machine")
    blurb: qsTr("Signage machines on this network that aren’t part of a library yet. "
                + "Each one joins with the code on its screen and this library’s admin password.")
    cardWidth: Style.modalWidestW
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

    // The machines, a table of a set height: many scroll, few leave it as tall.
    ListWell {
        id: machineWell
        Layout.fillWidth: true
        Layout.preferredHeight: dialog.wellHeight

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            // The columns' names are the well's bar.
            showHeader: false

            TableHeaderBar {
                id: machineHeader
                rightInset: Style.scrollGutter(machineList)

                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Name")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: dialog.addressW
                    label: qsTr("Address")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: dialog.versionW + 6
                    label: qsTr("Version")
                }
            }

            ListView {
                id: machineList
                Layout.fillWidth: true
                Layout.fillHeight: true
                // The bar a gap in from the well's edge, as the Library's is.
                Layout.rightMargin: Style.scrollGap
                // Inset and apart, as the Libraries & Profiles wells' rows are.
                topMargin: 6
                bottomMargin: 6
                leftMargin: 6
                rightMargin: Style.scrollGutter(machineList)
                spacing: 3
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}

                // The machines are handed over here rather than bound: a new
                // list (one heard, one showing its code) would have the view
                // start again from the top, and where it was is kept.
                function show() {
                    const y = machineList.contentY
                    machineList.model = dialog.machines
                    const top = machineList.originY - machineList.topMargin
                    const bottom = Math.max(top, machineList.originY + machineList.contentHeight
                                                 + machineList.bottomMargin - machineList.height)
                    machineList.contentY = Math.max(top, Math.min(y, bottom))
                }
                Component.onCompleted: machineList.show()
                Connections {
                    target: dialog
                    function onMachinesChanged() { machineList.show() }
                }

                delegate: TableRow {
                    id: machineRow
                    required property var modelData
                    selected: dialog.picked === machineRow.modelData.machine
                    // None other is picked while one is being added.
                    enabled: !dialog.adding
                    opacity: machineRow.enabled ? 1 : Style.offOpacity
                    onClicked: dialog.pick(machineRow.modelData.machine)

                    // Its glyph, then its name.
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Image {
                            id: machineGlyph
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            width: 14
                            height: 14
                            source: Icons.url("tv", Style.textSoft, 2)
                            sourceSize: Qt.size(14, 14)
                        }
                        Text {
                            anchors.left: machineGlyph.right
                            anchors.right: parent.right
                            anchors.leftMargin: 8
                            anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: machineRow.modelData.name
                            color: machineRow.selected ? Style.textStrong : Style.textBright
                            font.pixelSize: Style.fontBody
                            font.weight: Font.DemiBold
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                        }
                    }
                    TableGroove {}
                    TableTextCell {
                        Layout.preferredWidth: dialog.addressW
                        text: machineRow.modelData.address
                        ink: Style.textSoft
                    }
                    TableGroove {}
                    TableTextCell {
                        Layout.preferredWidth: dialog.versionW
                        text: machineRow.modelData.version
                        ink: Style.textSoft
                    }
                }

                // None heard yet.
                EmptyListNote {
                    visible: machineList.count === 0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    title: qsTr("Looking for signage machines ready to pair…")
                }
            }
        }
    }

    // The code and the password, side by side; either may be typed at any time.
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 6
        spacing: 10

        ColumnLayout {
            // Its field fills it, which would have it fill the row too.
            Layout.fillWidth: false
            Layout.preferredWidth: Style.fieldMediumW
            spacing: 4
            Text {
                text: qsTr("Code on the screen")
                color: Style.textMuted
                font.pixelSize: Style.fontSmall
            }
            DialogField {
                objectName: "pairingCodeField"
                Layout.fillWidth: true
                text: dialog.code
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
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Text {
                text: qsTr("Library admin password")
                color: Style.textMuted
                font.pixelSize: Style.fontSmall
            }
            DialogField {
                objectName: "pairingPasswordField"
                Layout.fillWidth: true
                password: true
                // Dots while it is typed too, as an admin password's are.
                echoMode: TextInput.Password
                text: dialog.password
                onEdited: function (v) {
                    dialog.password = v
                    dialog.error = ""
                }
                onSubmitted: dialog.submit()
            }
        }
    }
    // The machine shows the key of the computer it shows its code for: this
    // one's, unless another passes on what is typed here.
    Text {
        objectName: "pairingKey"
        Layout.fillWidth: true
        visible: dialog.showing
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        text: qsTr("The screen names this computer’s key, %1. If it names another, don’t type its code.")
              .arg(dialog.pairing ? dialog.pairing.key : "")
        color: Style.textMuted
        font.pixelSize: Style.fontSmall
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
