pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import SeventhSlide

// Configure Signage, the Signage page's Edit window for a signage machine
// (``SettingsSignageState.editAsked``). A WindowShell over Settings, with
// two pages on its rail:
// Destinations, its screens, the NDI® sources it sends and its DeckLink
// devices, in the destinations table the Output window has (DestinationsTable),
// edited through the machine's (``signageMachines.destinationEditor``); and
// Updates (MachineUpdatesPage), its SeventhSlide's. Each
// change is kept as it is made; Close (or Escape, or a click outside) leaves.
//
// A focus scope that takes the keys while open, so Escape reaches it.
FocusScope {
    id: card

    required property SessionFacade session
    readonly property SignageMachinesController machines: card.session ? card.session.signageMachines : null
    property bool open: false
    /// The machine it shows, by id.
    property string machineId: ""
    /// The page showing: "destinations" or "updates".
    property string page: "destinations"
    /// Where the keys go back to on closing when what held them is gone.
    property Item returnFocusTo: null

    /// The machine as ``SignageMachinesController.all`` lists it now; null
    /// once it is gone.
    readonly property var machine: card.machines ? card.machines.all.find(m => m.machine === card.machineId) || null
                                                 : null
    // Removed from the library meanwhile: nothing left to set up.
    onMachineChanged: if (card.open && card.machine === null) card.close()

    /// Open on machine ``machineId``.
    function edit(machineId) {
        card.machineId = machineId
        card.machines.destinationEditor.machine = machineId
        card.page = "destinations"
        shell.errorText = ""
        updates.resetHours()
        card._restoreFocus = card.Window.activeFocusItem
        card.open = true
        card.forceActiveFocus()
        table.refreshRuntimes()
        table.loadDestinations()
    }

    function close() {
        card.open = false
        if (card.machines)
            card.machines.destinationEditor.machine = ""
    }

    /// Whatever held the keys before the window opened (in Settings), so
    /// closing hands them back; ``returnFocusTo`` once it is gone.
    property Item _restoreFocus: null
    onOpenChanged: {
        if (card.open)
            return
        const back = card._restoreFocus || card.returnFocusTo
        card._restoreFocus = null
        if (back)
            back.forceActiveFocus()
    }

    visible: card.open
    focus: card.open
    // Over Settings, which opens it from its Signage page.
    z: Style.sheetZ + 1
    parent: Window.window ? Window.window.contentItem : parent
    width: visible && parent ? parent.width : 0
    height: visible && parent ? parent.height : 0

    Keys.onEscapePressed: function (event) {
        card.close()
        event.accepted = true
    }

    OutputDestinationsState {
        id: table
        session: card.session
        editor: card.machines ? card.machines.destinationEditor : null
        outputId: card.machineId
        outputName: card.machine ? String(card.machine.name) : ""
        // Whichever output a program sends it drives it: a usual one's size
        // is where Match output starts from when switched off.
        canvasW: 1920
        canvasH: 1080
        shown: card.open && card.page === "destinations"
        onReported: function (error) { shell.errorText = error }
    }

    MachineUpdatesState {
        id: updates
        machines: card.machines
        machine: card.machine
        notes: card.session ? card.session.releaseNotes : null
        thisVersion: card.session ? card.session.updates.version : ""
        shown: card.open && card.page === "updates"
        onReported: function (error) { shell.errorText = error }
    }

    ModalScrim {
        anchors.fill: parent
        tint: Style.sheetScrim
        onClicked: card.close()
    }

    WindowShell {
        id: shell
        anchors.centerIn: parent
        width: Math.min(Style.machineWindowW, parent.width - 40)
        height: Math.min(Style.machineWindowH, parent.height - 40)
        title: qsTr("Configure Signage")
        pages: [
            { id: "destinations", label: qsTr("Destinations"), icon: "display" },
            { id: "updates", label: qsTr("Updates"), icon: "download" }
        ]
        page: card.page
        onPageActivated: function (id) {
            // A field being typed in commits what it holds as it is left.
            card.forceActiveFocus()
            shell.errorText = ""
            card.page = id
        }
        closeOnly: true
        onCanceled: card.close()

        ColumnLayout {
            anchors.fill: parent
            visible: card.page === "destinations"
            spacing: 14

            PageHeader {
                Layout.fillWidth: true
                title: qsTr("Destinations")
                text: card.machine && !card.machine.found
                      ? qsTr("Its screens and other destinations, set up once whatever it plays. It is not "
                             + "connected to this computer: these are set against what it last said it has.")
                      : qsTr("Its screens and other destinations, set up once whatever it plays. Sending it a "
                             + "program picks which of the program’s outputs each one shows.")
            }

            DestinationsTable {
                objectName: "machineDestinationsTable"
                Layout.fillWidth: true
                Layout.fillHeight: true
                dialog: table
                emptyTitle: qsTr("Nowhere to show programs yet")
                emptyHint: qsTr("Use New to add the machine’s screens, an NDI source or a DeckLink device.")
            }
        }

        MachineUpdatesPage {
            objectName: "machineUpdatesPage"
            anchors.fill: parent
            visible: card.page === "updates"
            dialog: updates
        }
    }
}
