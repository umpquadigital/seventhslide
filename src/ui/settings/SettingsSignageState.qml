import QtQuick
import SeventhSlide

// The Settings dialog's Signage page: the open library's signage machines,
// what each was sent and how that stands, those the search leaves; for the
// machine picked, Stop, and Edit: its destinations, set up once for
// whatever it plays (Send in Configure Programs picks which of a program's
// outputs drives each), and its updates. Machines are added from the Sync page
// (Add a Signage Machine…).
//
// The dialog shows what this asks for: ``reported`` errors in its footer,
// and the machine's Edit window for ``editAsked``.
QtObject {
    id: state

    required property SessionFacade session
    readonly property SignageMachinesController machines: state.session ? state.session.signageMachines : null

    /// The machine picked, by id; "" for none.
    property string selectedMachine: ""
    /// The search: the machines listed are those whose names have its words.
    property string search: ""
    readonly property bool searching: state.search.trim().length > 0

    signal reported(string error)
    /// Edit was asked for, of machine ``machine``.
    signal editAsked(string machine)

    readonly property bool editable: !!state.machines && state.machines.editable
    /// Those the search leaves: connected here first, then the others.
    readonly property var machineRows: {
        const all = state.machines ? state.machines.all.filter(m => SearchText.matches(String(m.name), state.search))
                                   : []
        return all.filter(m => m.found).concat(all.filter(m => !m.found))
    }
    /// The machine picked, while it is listed; null for none.
    readonly property var machine: state.machineRows.find(m => m.machine === state.selectedMachine) || null
    /// The program the picked machine was sent last; null for none, or a
    /// Stop.
    readonly property var sentHere: state.machine && state.machine.sent && !state.machine.sent.stop
                                    ? state.machine.sent : null
    readonly property bool canStop: state.editable && state.sentHere !== null

    /// What ``m``, a machine listed, was sent last.
    function playsText(m) {
        if (!m.sent)
            return qsTr("Nothing sent")
        if (m.sent.stop)
            return qsTr("Nothing (stopped)")
        return m.sent.gone ? qsTr("A deleted program") : String(m.sent.name)
    }
    /// How what ``m`` was sent stands, or where it is.
    function stateText(m) {
        if (m.problem.length)
            return m.problem
        if (m.otherProtocol)
            return m.versions === "newer" ? qsTr("Runs a newer SeventhSlide")
                 : m.versions === "older" ? qsTr("Waiting to update")
                 : qsTr("Does not sync with this computer")
        if (m.found && m.update.state === "installing")
            return qsTr("Updating to %1").arg(m.update.version)
        if (m.sent && !m.delivered) {
            if (!m.found && !m.heardThrough.length)
                return qsTr("Sent; it plays it once a computer of the library reaches it")
            return m.fetching ? qsTr("On its way") : qsTr("Sent")
        }
        if (m.sent && !m.sent.stop && m.upToDate === false)
            return qsTr("Changes not sent")
        if (m.sent && !m.sent.stop && m.upToDate === true && m.found)
            return qsTr("Up to date")
        if (!m.found && m.heardThrough.length) {
            return qsTr("Heard through %1, %2").arg(m.heardThrough)
                                               .arg(new Date(m.heardAt).toLocaleString(Qt.locale(), Locale.ShortFormat))
        }
        if (!m.found) {
            return m.reportedAt.length
                    ? qsTr("Not connected; last heard %1").arg(new Date(m.reportedAt)
                                                                   .toLocaleDateString(Qt.locale(), Locale.ShortFormat))
                    : qsTr("Never heard")
        }
        return qsTr("Connected")
    }

    function pick(machine) {
        state.selectedMachine = machine
    }
    /// The picked machine, in its window.
    function edit() {
        if (state.machine)
            state.editAsked(state.machine.machine)
    }

    function stop() {
        state.reported(state.machines.stop(state.selectedMachine))
    }
}
