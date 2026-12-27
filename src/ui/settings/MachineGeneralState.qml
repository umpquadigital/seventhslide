import QtQuick
import SeventhSlide

// The General page of a signage machine's Edit window (MachineEditDialog).
QtObject {
    id: state

    required property SessionFacade session
    readonly property SignageMachinesController machines: state.session.signageMachines
    /// The machine as ``SignageMachinesController.all`` lists it now; null for
    /// none.
    required property var machine
    property bool shown: false

    signal reported(string error)

    readonly property bool editable: state.machines.editable
    /// It is connected here, to be told its name and of its updates.
    readonly property bool found: !!state.machine && state.machine.found
    /// It speaks another protocol, as it runs an older SeventhSlide.
    readonly property bool tooOld: !!state.machine && state.machine.otherProtocol
                                   && state.machine.versions === "older"
    readonly property string name: state.machine ? String(state.machine.name) : ""
    /// The name it was told to go by and has not said it does; empty when
    /// there is none.
    property string nameTold: ""
    readonly property string nameText: state.nameTold || state.name
    onNameChanged: state.nameTold = ""
    /// The SeventhSlide it runs; empty while it has not said.
    readonly property string version: state.machine ? String(state.machine.app) : ""
    /// How its updates stand (``SignageMachinesController.all``'s ``update``);
    /// its ``state`` is undefined while it has said nothing of them.
    readonly property var update: state.machine ? state.machine.update : ({})
    readonly property bool checking: !!state.update.checking
    readonly property bool busy: ["downloading", "installing"].includes(state.update.state)

    /// Under Check for updates: what a check is doing or came to, else when
    /// the last one was.
    readonly property string checkState: {
        const m = state.machine
        if (!m)
            return ""
        if (!state.version.length)
            return qsTr("Shown once the machine is heard.")
        if (m.otherProtocol)
            return state.tooOld ? qsTr("Too old to sync with this computer until it has updated.")
                 : m.versions === "newer" ? qsTr("Update SeventhSlide on this computer to sync with it.")
                 : qsTr("Its SeventhSlide does not sync with this computer’s.")
        if (state.checking)
            return qsTr("Checking for updates…")
        if (state.checkFailed)
            return state.update.trouble
        if (state.cannotCheck)
            return state.update.why
        const when = DateText.momentText(state.update.checked)
        if (!when.length)
            return qsTr("Not checked yet.")
        return state.update.state === "current" ? qsTr("Up to date. Last checked %1.").arg(when)
                                                : qsTr("Last checked %1.").arg(when)
    }
    readonly property bool checkFailed: !state.checking && !!state.update.trouble
    /// It cannot update itself, so does not check: ``update.why`` says why.
    readonly property bool cannotCheck: state.update.state === "cannot" && !state.update.version
    /// Connected here, able to, and not already at it.
    readonly property bool canCheck: state.editable && state.found && !state.checking && !state.cannotCheck
                                     && !state.busy

    /// The newer release it may install, or is installing; empty for none.
    /// One too old to say may have this computer's.
    readonly property string available: state.tooOld ? state.session.updates.version
                                                    : String(state.update.version || "")
    readonly property string releaseState: {
        if (state.tooOld)
            return ""
        const update = state.update
        switch (update.state) {
        case "downloading":
            return qsTr("Downloading…")
        case "waiting":
            return update.why.length
                    ? qsTr("Downloaded. %1").arg(update.why)
                    : qsTr("Downloaded. Installs at %1.").arg(DateText.timeText(update.from))
        case "installing":
            return qsTr("Installing…")
        case "failed":
        case "cannot":
            return update.why
        }
        return ""
    }
    readonly property bool releaseFailed: ["failed", "cannot"].includes(state.update.state)
    /// It is here to be told: connected, or too old to be.
    readonly property bool canInstall: state.editable
        && (state.tooOld || (state.found && !state.busy && state.update.state !== "cannot"))

    readonly property Binding _notes: Binding {
        target: state.session.releaseNotes
        property: "version"
        value: state.shown ? state.available : ""
    }

    readonly property bool automatic: !!state.machine && state.machine.updateAutomatic
    /// The release channel it takes updates from, ``stable`` or ``beta``;
    /// empty while it has not said.
    readonly property string channel: String(state.update.channel || "")
    /// Connected here, and said; the release being downloaded or installed
    /// stays the one it was.
    readonly property bool canSetChannel: state.editable && state.found && state.channel.length > 0
                                          && !state.busy
    readonly property var hours: state.machine ? state.machine.updateHours : null
    /// Each end as it is being typed; null while it is not.
    property var typedFrom: null
    property var typedTo: null
    /// Each end as its field shows it; a new pair starts as 2 to 5 in the morning.
    readonly property string fromText: state.typedFrom ?? DateText.timeText(
                                           state.hoursTold?.from || state.hours?.from || "02:00")
    readonly property string toText: state.typedTo ?? DateText.timeText(
                                         state.hoursTold?.to || state.hours?.to || "05:00")
    /// In text, so that a machine heard again with the same ones changes
    /// nothing here.
    readonly property string hoursKept: state.hours ? state.hours.from + "-" + state.hours.to : ""
    /// The hours it was told to keep and has not said it does: {from, to}, both
    /// empty for none; null when there is nothing it has not said.
    property var hoursTold: null
    readonly property bool hoursSet: state.hoursTold ? state.hoursTold.from.length > 0 : !!state.hours
    onHoursKeptChanged: state.hoursTold = null

    /// Have the machine be called what was typed: as the field is left, so it
    /// may be as it was.
    function setName(typed) {
        const name = typed.trim()
        if (!state.machine || name === state.nameText)
            return
        const error = state.machines.rename(state.machine.machine, name)
        state.reported(error)
        state.nameTold = error.length ? "" : name
    }

    // checkNow, install, setAutomatic, setChannel and chooseHours are asked for
    // by controls that are off or hidden without a machine.
    function checkNow() {
        state.reported(state.machines.checkNow(state.machine.machine))
    }
    function install() {
        state.reported(state.machines.updateNow(state.machine.machine))
    }
    function setAutomatic(on) {
        state.reported(state.machines.setUpdateAutomatic(state.machine.machine, on))
    }
    /// Take betas as well as final releases, or (``beta`` off) final releases
    /// only.
    function setChannel(beta) {
        state.reported(state.machines.setUpdateChannel(state.machine.machine, beta))
    }
    /// As the window opens: nothing typed, and nothing asked.
    function reset() {
        state.nameTold = ""
        state.resetHours()
    }
    /// The hours as the machine has them.
    function resetHours() {
        state.typedFrom = null
        state.typedTo = null
        state.hoursTold = null
    }
    /// Update between the two times, or (``between`` off) at any time.
    function chooseHours(between) {
        if (between)
            state.keepHours()
        else
            state.tell("", "")
    }
    /// Tell the machine the hours typed, once both are times: as a field is
    /// left, so they may be as they were.
    function keepHours() {
        if (!state.machine)
            return
        const from = DateText.parseTime(state.fromText)
        const to = DateText.parseTime(state.toText)
        if (!from || !to) {
            const typed = from ? state.toText : state.fromText
            state.reported(qsTr("“%1” is not a time. Try %2.").arg(typed.trim())
                                                              .arg(DateText.timeExample(2, 0)))
            return
        }
        state.typedFrom = null
        state.typedTo = null
        const kept = state.hoursTold ?? state.hours
        if (from !== kept?.from || to !== kept?.to)
            state.tell(from, to)
    }
    /// Have the machine keep the hours ``from`` to ``to``, or none (both
    /// empty). Refused, what it has shows again.
    function tell(from, to) {
        const error = state.machines.setUpdateHours(state.machine.machine, from, to)
        state.reported(error)
        if (error.length)
            state.resetHours()
        else
            state.hoursTold = { from: from, to: to }
    }
}
