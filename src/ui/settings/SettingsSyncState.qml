import QtQuick
import SeventhSlide

// The Settings dialog's Sync tab: this computer's name and the pause, the
// open library synced or not, its computers and its admin work. Every
// action is done at once, not with the dialog's Save. The admin password is
// asked for each change and forgotten after it (SyncController); a code to
// pass on or to write down is shown once, by the dialog.
QtObject {
    id: state

    required property SessionFacade session
    /// Null in a build or a test without sync.
    property SyncController sync: null
    readonly property bool available: state.sync !== null
    /// Why there is none, for the operator.
    readonly property string offReason: state.session ? state.session.syncOff : ""
    /// The open library, as the controller says it.
    readonly property var library: state.available ? state.sync.openLibrary : ({})
    readonly property bool synced: !!state.library.synced
    readonly property bool viewer: state.library.role === "viewer"
    readonly property var computers: state.library.computers || []
    /// Admin work takes the locked admin key: an editor's, or a viewer's given one.
    readonly property bool holdsAdminKey: {
        for (let i = 0; i < state.computers.length; ++i) {
            if (state.computers[i].thisComputer)
                return !!state.computers[i].holdsAdminKey
        }
        return false
    }
    readonly property bool canAdmin: state.synced && state.holdsAdminKey && state.library.state !== "removed"
    readonly property bool working: state.available && state.sync.working
    /// Changes are going in or out now, so Sync Now has nothing to add.
    readonly property bool syncing: ["starting", "joining", "downloading", "sending", "refreshing"]
                                    .indexOf(state.library.state) >= 0

    /// The row picked in the list (its ``key``: a computer, or an invite
    /// waiting for its computer), which the Edit and Remove buttons act on.
    property string selectedKey: ""
    readonly property var selectedComputer: {
        for (let i = 0; i < state.computers.length; ++i) {
            if (state.computers[i].key === state.selectedKey)
                return state.computers[i]
        }
        return null
    }
    /// Any row but this computer's may be edited: its addresses need no
    /// password, as they go on no list and the key (or the invite) is still
    /// checked there; its role takes the admin.
    readonly property bool canEditSelected: state.synced && !!state.selectedComputer
                                            && !state.selectedComputer.thisComputer
    /// The admin can remove the picked computer, or withdraw the picked invite.
    readonly property bool canRemoveSelected: state.canAdmin && state.canEditSelected

    /// What each field on the page shows as set.
    readonly property string nameText: state.available ? state.sync.computerName : ""
    readonly property string portText: state.available && state.sync.chosenPort > 0 ? String(state.sync.chosenPort) : ""
    readonly property string addressesText: state.available ? state.sync.reachAddresses.join(", ") : ""
    readonly property string uploadCapText: state.available ? state.sync.uploadCap : ""

    /// The error the dialog shows now.
    property string shownError: ""
    /// The field last refused, and why.
    property string refusedField: ""
    property string refusedWhy: ""

    /// The action waiting for the admin password, and what it needs.
    property string pending: ""
    property var pendingArgs: ({})
    /// The role of the invite made last, for what is said of its code.
    property string invitedRole: ""

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    /// Ask for the admin password: ``title`` says for what.
    signal passwordAsked(string title)
    /// Add a Signage Machine… was picked.
    signal addSignageAsked()
    /// Ask for a new password: ``mode`` is "online" (none before it),
    /// "change" (the current one first) or "recover" (the recovery code
    /// first).
    signal newPasswordAsked(string mode)
    /// An image file for this computer's picture is wanted.
    signal pictureFileAsked()
    /// Edit ``row`` (of ``computers``): its role, when ``canAdmin``, and the
    /// addresses it is reached at from here.
    signal editAsked(var row)
    /// Show a code to pass on or to write down; ``qr`` draws it as a QR
    /// code too.
    signal codeShown(string title, string blurb, string code, bool qr)
    /// Tell the operator something went as asked.
    signal noticeShown(string title, string text)
    /// Confirm before ``action`` (a removal, stopping).
    signal confirmAsked(string title, string text, string action)

    function reset() {
        state.pending = ""
        state.pendingArgs = ({})
        state.selectedKey = ""
    }

    /// ``field`` was entered or left with ``typed``: set by ``set``, unless it
    /// is ``stored`` already. One only passed through clears no other error,
    /// but put back as it was clears its own.
    function setField(field, typed, stored, set) {
        const refused = state.refusedField === field && state.refusedWhy === state.shownError
        if (!state.available || (typed === stored && !refused))
            return
        const err = set(typed)
        state.refusedField = err.length ? field : ""
        state.refusedWhy = err
        state.reported(err)
    }

    function setName(name) {
        state.setField("name", name, state.nameText, v => state.sync.setComputerName(v))
    }

    function setPicture(glyph, colour) {
        if (state.available)
            state.reported(state.sync.setComputerPicture(glyph, colour))
    }

    function askPictureFile() { state.pictureFileAsked() }

    function setPictureFile(url) {
        if (state.available)
            state.reported(state.sync.setComputerPictureFile(url))
    }

    function setPause(pause) {
        if (state.available)
            state.reported(state.sync.setPauseDuringServices(pause))
    }

    function setReachAddresses(addresses) {
        state.setField("addresses", addresses, state.addressesText, v => state.sync.setReachAddresses(v))
    }

    function setChosenPort(port) {
        state.setField("port", port, state.portText, v => state.sync.setChosenPort(v))
    }

    function setShareAddress(share) {
        if (state.available)
            state.reported(state.sync.setShareAddress(share))
    }

    function setUploadCap(megabits) {
        state.setField("uploadCap", megabits, state.uploadCapText, v => state.sync.setUploadCap(v))
    }

    function editSelected() {
        if (state.canEditSelected && !state.working)
            state.editAsked(state.selectedComputer)
    }

    /// ``iso`` (a time as sync writes it) as the short date, with the year in
    /// full: 11/27/2026, not 11/27/26. Empty for nothing, or for something that
    /// is not a time (written by another computer).
    function dateText(iso) {
        const at = iso ? new Date(iso) : null
        if (!at || isNaN(at.getTime()))
            return ""
        return at.toLocaleDateString(Qt.locale(), Qt.locale().dateFormat(Locale.ShortFormat).replace(/y+/, "yyyy"))
    }

    /// ``iso`` as ``dateText`` has it, then the short time: "11/27/2026, 9:05 AM".
    function dateTimeText(iso) {
        const date = state.dateText(iso)
        return date ? qsTr("%1, %2", "a date, then a time").arg(date)
                      .arg(new Date(iso).toLocaleTimeString(Qt.locale(), Locale.ShortFormat))
                    : ""
    }

    /// ``typed`` as one more address for ``row``, beside those ``added``
    /// already: ``{address}`` or ``{error}``.
    function readAddress(row, typed, added) {
        return state.sync.readAddress(typed, row.addresses, added)
    }

    /// From the Edit card: ``addresses`` typed for ``row``, when they differ
    /// from those it had, are set at once, on this computer (setting them
    /// starts its connecting over); a role or admin key that differs then asks
    /// the password.
    function saveEdit(row, role, holds, addresses) {
        const same = addresses.length === row.typedAddresses.length
                     && addresses.every((a, i) => a === row.typedAddresses[i])
        const err = same ? ""
                  : row.invite ? state.sync.setInviteAddresses(row.invite, addresses)
                  : state.sync.setComputerAddresses(row.machine, addresses)
        state.reported(err)
        if (err.length || row.invite || !state.canAdmin)
            return
        const viewer = role === "viewer"
        if (role !== row.role || (viewer && holds !== !!row.holdsAdminKey)) {
            state.withPassword("role", { machine: row.machine, role: role, holds: viewer && holds },
                               role !== row.role ? (viewer ? qsTr("Make a viewer") : qsTr("Make an editor"))
                               : holds ? qsTr("Give the admin key") : qsTr("Stop sending the admin key"))
        }
    }

    function setAutomatic(automatically) {
        if (state.available)
            state.reported(state.sync.setSyncAutomatically(automatically))
    }

    /// Ask the password, then do ``action`` with ``args``.
    function withPassword(action, args, title) {
        state.pending = action
        state.pendingArgs = args
        state.passwordAsked(title)
    }

    function submitPassword(password) {
        const a = state.pendingArgs
        let err = ""
        switch (state.pending) {
        case "invite":
            state.invitedRole = a.role
            err = state.sync.admin.invite(a.role, 7, password)
            break
        case "withdraw": err = state.sync.admin.withdrawInvite(a.invite, password); break
        case "role": err = state.sync.admin.setRole(a.machine, a.role, a.holds, password); break
        case "remove": err = state.sync.admin.removeComputer(a.machine, password); break
        case "limit": err = state.sync.admin.setSizeLimit(a.gigabytes, password); break
        case "recovery": err = state.sync.admin.newRecoveryCode(password); break
        }
        // A computer removed, or an invite withdrawn, is no longer one to pick;
        // one whose role changed still is, to edit again.
        if (state.pending === "remove" || state.pending === "withdraw")
            state.selectedKey = ""
        state.pending = ""
        state.pendingArgs = ({})
        state.reported(err)
    }

    /// From the new-password card: ``first`` is the current password or the
    /// recovery code (empty when putting the library online).
    function submitNewPassword(mode, first, fresh) {
        const err = mode === "online" ? state.sync.putOnline(fresh)
                  : state.sync.admin.changePassword(first, fresh, mode === "recover")
        state.reported(err)
    }

    function passphraseProblem(text) {
        return state.available ? state.sync.passphraseProblem(text) : ""
    }

    function putOnline() { state.newPasswordAsked("online") }
    function changePassword() { state.newPasswordAsked("change") }
    function recoverPassword() { state.newPasswordAsked("recover") }
    function newRecoveryCode() { state.withPassword("recovery", {}, qsTr("New recovery code")) }
    function invite(role) {
        state.withPassword("invite", { role: role },
                           role === "viewer" ? qsTr("Invite a viewer")
                           : role === "signage" ? qsTr("Invite a signage machine")
                           : qsTr("Invite an editor"))
    }
    /// A computer's ``role`` as the page names it.
    function roleText(role) {
        return role === "viewer" ? qsTr("Viewer") : role === "signage" ? qsTr("Signage") : qsTr("Editor")
    }
    function removeSelected() {
        if (!state.canRemoveSelected)
            return
        if (state.selectedComputer.invite)
            state.askWithdraw(state.selectedComputer)
        else
            state.askRemove(state.selectedComputer)
    }
    function askWithdraw(row) {
        state.pendingArgs = { invite: row.invite }
        state.confirmAsked(qsTr("Withdraw invite"),
                           qsTr("Withdraw this invite? No computer can join by it from now on, wherever "
                                + "its code was given. A computer that joined by it while this one "
                                + "could not hear does not count either."),
                           "withdraw")
    }
    function askRemove(computer) {
        state.pendingArgs = { machine: computer.machine }
        state.confirmAsked(qsTr("Remove computer"),
                           qsTr("Remove “%1” from the library? What it already sent stays. To keep "
                                + "it out, withdraw too any invite it may hold.").arg(computer.name),
                           "remove")
    }
    /// ``gigabytes`` as it was typed.
    function setLimit(gigabytes) {
        const err = state.sync.admin.sizeLimitProblem(gigabytes)
        state.reported(err)
        if (!err.length)
            state.withPassword("limit", { gigabytes: gigabytes }, qsTr("Size limit"))
    }
    function askStopSyncing() {
        state.confirmAsked(qsTr("Stop syncing"),
                           qsTr("Stop syncing “%1” on this computer? It stays here as a library of its "
                                + "own, and this computer leaves the library’s list of computers.")
                           .arg(state.library.name || ""),
                           "stop")
    }
    function syncNow() {
        if (state.available)
            state.sync.syncNow()
    }
    /// Take the library, apart from the others, as they have it: a copy of
    /// it as it is here first, or none.
    function refresh(keepCopy) {
        if (state.available)
            state.reported(state.sync.refreshLibrary(state.session.libraries.activeId, keepCopy))
    }

    /// A confirm was accepted.
    function confirmed(action) {
        if (action === "remove") {
            state.withPassword("remove", state.pendingArgs, qsTr("Remove computer"))
        } else if (action === "withdraw") {
            state.withPassword("withdraw", state.pendingArgs, qsTr("Withdraw invite"))
        } else if (action === "stop") {
            state.reported(state.sync.stopSyncing(state.session.libraries.activeId))
        }
    }

    /// What came of an action the controller ran.
    function finished(action, result) {
        // The window says what came of it, wherever it was asked.
        if (action === "refresh")
            return
        if (!result.ok) {
            state.reported(result.error)
            return
        }
        switch (action) {
        case "putOnline":
            state.codeShown(qsTr("Write down the recovery code"),
                            qsTr("The library is online. If the admin password is ever forgotten, "
                                 + "this code sets a new one. Write it down and keep it somewhere "
                                 + "safe: it is shown only now."),
                            result.recoveryCode, false)
            break
        case "invite":
            state.codeShown(qsTr("Invite"),
                            state.invitedRole === "signage"
                            ? qsTr("On the signage machine, in a terminal (over SSH), run seventhslide --signage "
                                   + "join followed by this code. It works once, for 7 days. Until then it waits among the "
                                   + "computers, where Edit can say where the machine is, if it can reach none "
                                   + "of these.")
                            : qsTr("On the computer joining: Settings › Libraries & Profiles › New… › Join a "
                                   + "synced library, and paste this code. It works once, for 7 days. Until "
                                   + "then it waits among the computers, where Edit can say where its "
                                   + "computer is, if that one can reach none of these."),
                            result.code, true)
            break
        case "password":
            if (result.recoveryCode)
                state.codeShown(qsTr("Write down the new recovery code"),
                                qsTr("The admin password is changed. The recovery code was used, so "
                                     + "here is a new one; the old one no longer works."),
                                result.recoveryCode, false)
            else
                state.noticeShown(qsTr("Password changed"),
                                  qsTr("The admin password is changed on every computer of the library."))
            break
        case "recovery":
            state.codeShown(qsTr("Write down the recovery code"),
                            qsTr("The old recovery code no longer works. Write this one down and keep it "
                                 + "somewhere safe: it is shown only now."),
                            result.recoveryCode, false)
            break
        case "stopSyncing":
            if (!result.heard)
                state.noticeShown(qsTr("Stopped syncing"),
                                  qsTr("No other computer of the library was there to hear that this one "
                                       + "left, so they may still list it. An admin can remove it from "
                                       + "the list on the Sync page of any editor computer."))
            break
        case "join":
            state.noticeShown(qsTr("Joining"),
                              qsTr("The library is coming. It opens here once all of it has arrived; "
                                   + "its row in the list of libraries shows how it is getting on."))
            break
        }
    }

    property Connections _results: Connections {
        target: state.sync
        function onFinished(action, result) { state.finished(action, result) }
    }
}
