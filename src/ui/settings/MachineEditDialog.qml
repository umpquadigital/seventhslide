import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Configure Signage, the Signage page's Edit window for a signage machine
// (``SettingsSignageState.editAsked``): General (MachineGeneralPage) and
// Destinations (DestinationsTable, over ``signageMachines.destinationEditor``).
// Each change is kept as it is made.
ModalWindow {
    id: card

    required property SessionFacade session
    readonly property SignageMachinesController machines: card.session.signageMachines
    property string machineId: ""
    /// The page showing: "general" or "destinations".
    property string page: "general"
    // The table follows what changes only while it shows.
    onPageChanged: if (card.page === "destinations") table.loadDestinations()

    /// The machine as ``SignageMachinesController.all`` lists it now; null
    /// once it is gone.
    readonly property var machine: card.machines.all.find(m => m.machine === card.machineId) || null
    // Removed from the library meanwhile: nothing left to set up.
    onMachineChanged: if (card.open && card.machine === null) card.close()

    /// Open on machine ``machineId``.
    function edit(machineId) {
        card.machineId = machineId
        card.machines.destinationEditor.machine = machineId
        card.page = "general"
        shell.errorText = ""
        general.reset()
        card.open = true
        table.refreshRuntimes()
    }

    function close() {
        card.open = false
        card.machines.destinationEditor.machine = ""
    }

    /// A field being typed in commits what it holds: refused, it keeps the
    /// window on its page to say why.
    function dismissInner() {
        shell.errorText = ""
        destinationsTable.finishTyping()
        return shell.errorText.length > 0
    }

    // Over Settings, which opens it from its Signage page.
    z: Style.sheetZ + 1

    OutputDestinationsState {
        id: table
        session: card.session
        editor: card.machines.destinationEditor
        outputId: card.machineId
        outputName: card.machine ? String(card.machine.name) : ""
        shown: card.open && card.page === "destinations"
        onReported: function (error) { shell.errorText = error }
    }

    MachineGeneralState {
        id: general
        session: card.session
        machine: card.machine
        shown: card.open && card.page === "general"
        onReported: function (error) { shell.errorText = error }
    }

    WindowShell {
        id: shell
        width: Math.min(Style.machineWindowW, parent.width - 40)
        height: Math.min(Style.machineWindowH, parent.height - 40)
        title: qsTr("Configure Signage")
        pages: [
            { id: "general", label: qsTr("General"), icon: "settings" },
            { id: "destinations", label: qsTr("Destinations"), icon: "display" }
        ]
        page: card.page
        onPageActivated: function (id) {
            if (!card.dismissInner())
                card.page = id
        }
        closeOnly: true
        onCanceled: card.cancel()

        MachineGeneralPage {
            objectName: "machineGeneralPage"
            visible: card.page === "general"
            dialog: general
        }

        ColumnLayout {
            anchors.fill: parent
            visible: card.page === "destinations"
            spacing: 14

            PageHeader {
                title: qsTr("Destinations")
                text: card.machine && !card.machine.found
                      ? qsTr("Its screens and other destinations, set up once whatever it plays. It is not "
                             + "connected to this computer: these are set against what it last said it has.")
                      : qsTr("Its screens and other destinations, set up once whatever it plays. Sending it a "
                             + "program picks which of the program’s outputs each one shows.")
            }

            DestinationsTable {
                id: destinationsTable
                objectName: "machineDestinationsTable"
                Layout.fillWidth: true
                Layout.fillHeight: true
                dialog: table
                emptyTitle: qsTr("Nowhere to show programs yet")
                emptyHint: qsTr("Use New to add the machine’s screens, an NDI source or a DeckLink device.")
            }
        }
    }
}
