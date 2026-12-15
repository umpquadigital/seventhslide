import QtQuick
import SeventhSlide

// The Updates page of a signage machine's Edit window (MachineEditDialog): the
// SeventhSlide the machine runs, its checks for a newer one, whether it
// installs one by itself, when and from which release channel, which the
// machine keeps, at once, and the newer release it found, installed from here.
QtObject {
    id: state

    required property SignageMachinesController machines
    /// The machine as ``SignageMachinesController.all`` lists it now; null for
    /// none.
    required property var machine
    /// The notes of the release it found, read while ``shown``.
    required property ReleaseNotes notes
    /// The SeventhSlide this computer runs.
    required property string thisVersion
    /// The page is on screen.
    property bool shown: false

    signal reported(string error)

    readonly property bool editable: !!state.machines && state.machines.editable
    /// It is connected here, to be told of its updates.
    readonly property bool found: !!state.machine && state.machine.found
    /// It speaks another protocol, as it runs an older SeventhSlide.
    readonly property bool tooOld: !!state.machine && state.machine.otherProtocol
                                   && state.machine.versions === "older"
    /// The SeventhSlide it runs; empty while it has not said.
    readonly property string version: state.machine ? String(state.machine.app) : ""
    /// How its updates stand (``SignageMachinesController.all``'s ``update``);
    /// its ``state`` is undefined while it has said nothing of them.
    readonly property var update: state.machine ? state.machine.update : ({})
    readonly property bool checking: !!state.update.checking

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
                                        && state.update.trouble.length > 0
    /// It cannot update itself, so does not check: ``update.why`` says why.
    readonly property bool cannotCheck: state.update.state === "cannot" && !state.update.version
    /// Connected here, able to, and not already at it.
    readonly property bool canCheck: state.editable && state.found && !state.checking && !state.cannotCheck
                                     && !["downloading", "installing"].includes(state.update.state)

    /// The newer release it may install, or is installing; empty for none.
    /// One too old to say may have this computer's.
    readonly property string available: state.tooOld ? state.thisVersion : String(state.update.version || "")
    /// How that stands, in a line.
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
        && (state.tooOld
            || (state.found && !["downloading", "installing", "cannot"].includes(state.update.state)))
    readonly property var releaseNotes: state.notes ? state.notes.notes : []
    readonly property string releaseUrl: state.notes ? state.notes.pageUrl : ""

    readonly property Binding _notes: Binding {
        target: state.notes
        property: "version"
        when: !!state.notes
        value: state.shown ? state.available : ""
    }

    /// It installs updates by itself.
    readonly property bool automatic: !!state.machine && state.machine.updateAutomatic
    /// The release channel it takes updates from, ``stable`` or ``beta``;
    /// empty while it has not said.
    readonly property string channel: String(state.update.channel || "")
    /// Connected here, and said; the release being downloaded or installed
    /// stays the one it was.
    readonly property bool canSetChannel: state.editable && state.found && state.channel.length > 0
                                          && !["downloading", "installing"].includes(state.update.state)
    /// Its update hours, and each end as its field shows it: as the machine
    /// has it, unless it is being typed.
    readonly property var hours: state.machine ? state.machine.updateHours : null
    property string draftFrom: ""
    property string draftTo: ""
    property bool fromTyped: false
    property bool toTyped: false
    /// In text, so that a machine heard again with the same ones changes
    /// nothing here.
    readonly property string hoursKept: state.hours ? state.hours.from + "-" + state.hours.to : ""
    /// The hours it was told to keep and has not said it does ("-" for none);
    /// empty when there is nothing it has not said.
    property string hoursTold: ""
    readonly property bool hoursSet: state.hoursTold.length ? state.hoursTold !== "-" : !!state.hours
    onHoursKeptChanged: {
        state.hoursTold = ""
        state.showHours()
    }

    function checkNow() {
        if (state.machine)
            state.reported(state.machines.checkNow(state.machine.machine))
    }
    function install() {
        if (state.machine)
            state.reported(state.machines.updateNow(state.machine.machine))
    }
    function setAutomatic(on) {
        if (state.machine)
            state.reported(state.machines.setUpdateAutomatic(state.machine.machine, on))
    }
    /// Take betas as well as final releases, or (``beta`` off) final releases
    /// only.
    function setChannel(beta) {
        if (state.machine)
            state.reported(state.machines.setUpdateChannel(state.machine.machine, beta))
    }
    /// The fields not being typed, as the machine's own hours are; a new pair
    /// starts as 2 to 5 in the morning.
    function showHours() {
        if (!state.fromTyped)
            state.draftFrom = DateText.timeText(state.hours ? state.hours.from : "02:00")
        if (!state.toTyped)
            state.draftTo = DateText.timeText(state.hours ? state.hours.to : "05:00")
    }
    /// Nothing typed, and nothing asked.
    function resetHours() {
        state.fromTyped = false
        state.toTyped = false
        state.hoursTold = ""
        state.showHours()
    }
    function typeFrom(text) {
        state.draftFrom = text
        state.fromTyped = true
    }
    function typeTo(text) {
        state.draftTo = text
        state.toTyped = true
    }
    /// Update between the two times, or (``between`` off) at any time.
    function chooseHours(between) {
        if (between === state.hoursSet || !state.machine)
            return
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
        const from = DateText.parseTime(state.draftFrom)
        const to = DateText.parseTime(state.draftTo)
        if (!from || !to) {
            const typed = from ? state.draftTo : state.draftFrom
            state.reported(qsTr("“%1” is not a time. Try %2.").arg(typed.trim())
                                                              .arg(DateText.timeExample(2, 0)))
            return
        }
        state.fromTyped = false
        state.toTyped = false
        if (from + "-" + to !== (state.hoursTold || state.hoursKept))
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
            state.hoursTold = from + "-" + to
    }
}
