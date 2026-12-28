import QtQuick
import SeventhSlide

// The destinations table (DestinationsTable): where an output is sent
// (screens, windows, sound devices, NDI, SRT, Blackmagic, virtual cameras),
// adding and removing them, and the targets a destination's menu picks from,
// for the Output window's Destinations page (a show's, ``show.destinations``)
// and a signage machine's (MachineDestinations). Every change persists at
// once; errors go out through ``reported``.
QtObject {
    id: state

    property SessionFacade session
    /// What it edits: a show's destinations, or a machine's.
    property DestinationEditor editor
    /// The output whose destinations these are (for a machine, the machine).
    property string outputId: ""
    /// The show's outputs, whose names "used by" labels say; null for a machine.
    property OutputListModel outputs: null
    /// The destinations run here: Live, the NDI transport and a closed
    /// window are theirs (DestinationEditor.local).
    readonly property bool local: !!state.editor && state.editor.local
    /// The table is on screen: the list follows its editor while it is.
    property bool shown: false
    /// ``change`` is running: it reloads the list itself, so the editor's
    /// ``changed`` does not.
    property bool editing: false
    /// The editor said it changed during the last ``change``, while shown.
    property bool changedWhileEditing: false
    /// The output's canvas in pixels (as General has it, saved or not): the
    /// size a destination matches, or scales down from. Not used for a
    /// machine's, driven by whichever output a program sends it.
    property int canvasW: 1920
    property int canvasH: 1080

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)

    property var destinations: []
    /// The destination whose settings show, or "" when there is none.
    property string selectedDestId: ""
    property var ndiRuntime: ({ available: false, version: "", message: "" })
    property var bmdRuntime: ({ available: false, installed: false, message: "" })
    /// What each kind of destination is on the editor's computer now
    /// (``editor.types()``), read again with the runtimes as the
    /// editor opens and as the New menu does (``refreshRuntimes``): a runtime
    /// installed meanwhile shows.
    property var destTypes: []
    property var bmdDevices: []
    property var bmdModes: []
    property var cameras: []
    /// What the selected display's, window's or sound device's sound can
    /// play on ({key, label}), a display's or window's none first.
    /// Read again when one is selected or its menu opens.
    property var soundDevices: []
    onOutputIdChanged: state.soundDevices = []
    onSelectedDestIdChanged: {
        state.soundDevices = []
        state.loadStreamCodecs()
    }
    /// The video codecs an SRT stream can use here ({key, available, encoder,
    /// hardware}). Asked for once an SRT destination shows: the first ask
    /// tries this computer's encoders.
    property var streamCodecs: []

    /// The devices destinations go to, and the list: as the tab opens. Each
    /// device probe asks the system, so a change reloads only the list
    /// (``reloadList``) and a menu its own devices as it opens.
    function loadDestinations() {
        // A machine's are read with the list.
        if (state.editor && state.outputId && state.local)
            state.loadDevices()
        state.reloadList()
    }

    /// What destinations can go to: this computer's virtual cameras and
    /// Blackmagic devices, probed now; a machine's as it last said. The
    /// editor tells of its displays by itself.
    function loadDevices() {
        state.cameras = state.editor.virtualCameras()
        state.bmdDevices = state.editor.blackmagicDevices()
    }

    /// The list again, after a change. This computer's devices are not asked
    /// for again; a machine's, which it says itself, are read with it.
    function reloadList() {
        if (!state.editor || !state.outputId) {
            state.destinations = []
            state.selectedDestId = ""
            return
        }
        if (!state.local)
            state.loadDevices()
        const list = state.editor.list(state.outputId)
        state.destinations = list
        // The selection stays while it exists; otherwise the first shows, so
        // the settings beside the list are never empty while there is one.
        if (!list.some(function (d) { return d.id === state.selectedDestId }))
            state.selectedDestId = list.length ? list[0].id : ""
        // A display's sound devices: this computer's once, as listing them
        // asks the sound system, and this runs after every change; a
        // machine's as it says it has them now.
        const shown = state.selectedDestination()
        if (shown?.sound && (!state.local || state.soundDevices.length === 0))
            state.loadSoundDevices()
        state.loadStreamCodecs()
    }

    /// The list again, for what running destinations report (receivers, a
    /// stream's connection): nothing else is asked for.
    function reloadStatus() {
        if (state.editor && state.outputId)
            state.destinations = state.editor.list(state.outputId)
    }

    /// The codecs an SRT stream can use, once one shows. Empty while this
    /// computer's encoders are being tried; asked again when they are known.
    function loadStreamCodecs() {
        const shown = state.selectedDestination()
        if (state.editor && shown && shown.type === "srt" && state.streamCodecs.length === 0)
            state.streamCodecs = state.editor.streamCodecs()
    }

    /// Show destination ``id``'s settings.
    function selectDestination(id) {
        if (state.selectedDestId === id)
            return
        state.selectedDestId = id
        state.loadSoundDevices()
    }

    /// The selected destination's sound devices, when it has a device.
    function loadSoundDevices() {
        const dest = state.selectedDestination()
        state.soundDevices = state.editor && dest?.sound ? state.editor.soundDevices(dest.id) : []
    }

    function selectedDestination() {
        return state.destinationById(state.selectedDestId)
    }

    /// The destination ``id`` as last loaded, or null.
    function destinationById(id) {
        return state.destinations.find(d => d.id === id) || null
    }

    function destTypeAvailable(type) {
        return !!state.destTypeInfo(type)?.available
    }

    /// The row for ``type`` from editor.types() ({type, label, icon, available,
    /// built, unavailable}), or null.
    function destTypeInfo(type) {
        return state.destTypes.find(t => t.type === type) || null
    }

    /// Read what each kind of destination is on the editor's computer again.
    function loadDestTypes() {
        const next = state.editor ? state.editor.types() : []
        // Unchanged, the New menu keeps its rows.
        if (JSON.stringify(next) !== JSON.stringify(state.destTypes))
            state.destTypes = next
    }

    /// Make one change by ``call``, an editor call that returns why it was
    /// refused, or "". Whether it was taken. The list reloads once it was, or
    /// when the host changed all the same (a card that could not start is
    /// switched off).
    function change(call) {
        let refusal = ""
        state.changedWhileEditing = false
        state.editing = true
        try {
            refusal = call()
        } finally {
            state.editing = false
        }
        state.reported(refusal)
        if (!refusal.length || state.changedWhileEditing)
            state.reloadList()
        return !refusal.length
    }

    function addDestination(type) {
        if (!state.editor || !state.destTypeAvailable(type))
            return
        state.change(() => {
            const added = state.editor.add(state.outputId, type)
            if (!added.error)
                state.selectedDestId = added.id
            return added.error || ""
        })
    }

    /// The position of destination ``id`` in the list, or -1.
    function destinationIndex(id) {
        return state.destinations.findIndex(function (d) { return d.id === id })
    }

    /// This computer's NDI transport, a session.ndiTransport key: every NDI
    /// source's.
    function setNdiTransport(transport) {
        if (state.session)
            state.reported(state.session.setNdiTransport(transport))
    }

    // --- A destination's format ---
    // A destination is drawn as the output is, or (not matching it) no
    // taller than a height picked, in the same shape: never larger, as there
    // is nothing more to send. An NDI source can instead carry the sound
    // alone. Not Blackmagic: its video mode decides its size. The host
    // keeps each destination's (maxHeight, video) and applies it live. Any
    // but a sound device can show just a part of the output (``part``).

    /// The sizes ``dest`` can be drawn at, largest first ({w, h, label}):
    /// in full, then the usual heights under it in its shape.
    function destSizeOptions(dest) {
        const rows = state.editor && dest
                     ? state.editor.sizeOptions(dest.id, state.canvasW, state.canvasH) : []
        return rows.map(function (r) {
            return { w: r.w, h: r.h, label: qsTr("%1p").arg(r.h) }
        })
    }

    /// The size ``dest`` is drawn at: in full, or the tallest option no
    /// taller than its own (the canvas may have shrunk since it was picked).
    function destSize(dest) {
        const options = state.destSizeOptions(dest)
        if (!options.length)
            return null
        if (!dest || !(dest.maxHeight > 0))
            return options[0]
        return options.find(o => o.h <= dest.maxHeight) || options[options.length - 1]
    }

    function destAudioOnly(dest) {
        return !!dest && dest.video === false
    }

    /// The Size dropdown: as the output is (0), each height it can be held
    /// to, and sound alone (-1) for one that can be sent so.
    function destSizeChoices(dest) {
        const sizes = state.destSizeOptions(dest)
        // One with no width takes the shape of whichever output drives it.
        const pixels = size => size && size.w > 0 ? qsTr("%1 × %2").arg(size.w).arg(size.h) : ""
        const choices = [{ value: 0, label: qsTr("Match output"), note: pixels(sizes[0]) },
                         ...sizes.map(size => ({ value: size.h, label: size.label, note: pixels(size) }))]
        if (dest && dest.soundAloneCapable)
            choices.push({ value: -1, label: qsTr("Audio only"), note: "" })
        return choices
    }

    /// The one of ``destSizeChoices`` that ``dest`` has; none while the canvas
    /// has no size to hold it to.
    function destSizeChoice(dest) {
        if (state.destAudioOnly(dest))
            return -1
        return dest && dest.maxHeight > 0 ? state.destSize(dest)?.h : 0
    }

    /// Give ``id`` one of ``destSizeChoices``, by its value.
    function setDestinationSize(id, choice) {
        state.change(() => state.editor.setFormat(id, Math.max(0, choice), choice !== -1))
    }

    /// The Frame rate dropdown: the usual ones, and Custom (-1).
    function destFrameRateOptions() {
        const rates = state.editor ? state.editor.frameRates : []
        return [...rates.map(rate => ({ value: rate, label: qsTr("%1 fps").arg(rate) })),
                { value: -1, label: qsTr("Custom…") }]
    }

    /// ``dest`` has a frame rate of its own, not one the dropdown lists.
    function destFrameRateTyped(dest) {
        return !!dest && !!state.editor && !state.editor.frameRates.includes(dest.frameRate)
    }

    /// The black bars the part ``dest`` shows leaves on its monitor, and the
    /// output that would fill it; "" for none.
    function destPartBarsText(dest) {
        const fit = state.editor && dest?.part
                    ? state.editor.partFit(dest.id, state.canvasW, state.canvasH) : {}
        if (!fit.screenW)
            return ""
        const bars = (fit.atSides
                      ? qsTr("This monitor is %1 × %2, so it has black bars at its sides.")
                      : qsTr("This monitor is %1 × %2, so it has black bars above and below."))
                         .arg(fit.screenW).arg(fit.screenH)
        return fit.fillW ? qsTr("%1 An output of %2 × %3 would fill it.").arg(bars).arg(fit.fillW).arg(fit.fillH)
                         : bars
    }

    /// The Rotation dropdown: how far clockwise the picture is turned.
    function destRotationOptions() {
        return [{ value: 0, label: qsTr("None") },
                { value: 90, label: qsTr("90° clockwise") },
                { value: 180, label: qsTr("180°") },
                { value: 270, label: qsTr("90° counterclockwise") }]
    }

    // --- An SRT stream ---

    /// The Video dropdown: each codec the editor's computer can encode,
    /// with the kind of encoder it would use where that is known (not a
    /// machine's).
    function streamCodecOptions() {
        const names = { h265: qsTr("H.265"), h264: qsTr("H.264") }
        return state.streamCodecs.filter(c => c.available).map(c => ({
            value: c.key, label: names[c.key] || c.key,
            note: !c.encoder ? "" : c.hardware ? qsTr("Hardware") : qsTr("Software")
        }))
    }

    /// The Bitrate dropdown: Automatic (what it picks for the size sent),
    /// then fixed rates.
    function streamBitrateOptions(dest) {
        const size = state.destSize(dest)
        const picked = state.editor && dest && size
                ? state.editor.automaticBitrate(dest.id, size.w, size.h) : 0
        const mbps = function (kbps) { return (kbps / 1000).toLocaleString(Qt.locale(), "f", 1) }
        return [{ value: 0, label: qsTr("Automatic"),
                  note: picked ? qsTr("%1 Mb/s").arg(mbps(picked)) : "" },
                ...[3000, 5000, 8000, 12000, 20000, 30000].map(
                    rate => ({ value: rate, label: qsTr("%1 Mb/s").arg(mbps(rate)) }))]
    }

    /// The line under an SRT destination saying where its stream is, or ""
    /// while it is not running.
    function streamStatusText(dest) {
        if (!dest || dest.type !== "srt" || !dest.enabled)
            return ""
        const s = dest.stream || {}
        const codec = s.codec === "h264" ? qsTr("H.264") : qsTr("H.265")
        switch (dest.streamState) {
        case "waiting": {
            const at = s.reachAt || []
            return at.length
                    ? qsTr("Waiting for a receiver. Open %1 in OBS, vMix or a decoder.")
                          .arg(at.join(qsTr(" or ")))
                    : qsTr("Waiting for a receiver on port %1.").arg(s.port)
        }
        case "connecting":
            return qsTr("Connecting to %1…").arg(s.address)
        case "sending":
            return qsTr("Sending %1 at %2 Mb/s, %3 encoder.")
                    .arg(codec)
                    .arg((dest.bitrateKbps / 1000).toLocaleString(Qt.locale(), "f", 1))
                    .arg(dest.encoderText || "")
        case "retrying":
            return qsTr("%1 Trying again.").arg(dest.streamError)
        case "failed":
            return dest.streamError
        }
        return ""
    }

    /// The name of the show's output ``id``; "" when it has none such.
    function outputNamed(id) {
        return state.outputs?.names[state.outputs.ids.indexOf(id)] ?? ""
    }

    /// A destination menu entry: its name, and the output already using it
    /// when that is not this one.
    function destMenuLabel(name, assignedOutput) {
        const user = assignedOutput === state.outputId ? "" : state.outputNamed(assignedOutput)
        return user ? qsTr("%1 (used by %2)").arg(name).arg(user) : name
    }

    function destReceiversText(dest) {
        if (!dest || dest.type !== "ndi" || !dest.live)
            return ""
        if (dest.receivers === 0)
            return qsTr("On the network, no receivers connected yet")
        return qsTr("%n receiver(s) connected", "", dest.receivers)
    }

    function destBmdDeviceLabel(dest) {
        if (!dest)
            return ""
        const device = state.destBmdDevice(dest)
        if (device)
            return device.label
        if (dest.targetKey && dest.targetKey.length)
            return qsTr("Not connected")
        return qsTr("Choose a device")
    }

    function destBmdModeLabel(dest) {
        if (!dest)
            return ""
        const mode = state.bmdModes.find(m => m.key === dest.modeKey)
        if (mode)
            return mode.name
        if (dest.modeName && dest.modeName.length)
            return dest.modeName
        // Empty mode is legitimate: the card picks until the operator does.
        return qsTr("Automatic")
    }

    /// A video mode in destination ``destId``'s mode menu: its name, and
    /// that it cannot be keyed when that destination is keyed.
    function destBmdModeMenuLabel(destId, mode) {
        const dest = state.destinationById(destId)
        return dest && dest.alpha && mode.canKey === false
               ? qsTr("%1 (cannot key)").arg(mode.name) : mode.name
    }

    /// How a Blackmagic destination keys (its row's bmdKeying): "off",
    /// "external" (fill and key) or "internal" (over the card's input); ""
    /// for another kind.
    function destBmdKeying(dest) {
        return dest && dest.type === "bmd" ? (dest.bmdKeying || "") : ""
    }

    /// The selected Blackmagic device's row, or null.
    function destBmdDevice(dest) {
        return dest && state.bmdDevices.find(d => d.key === dest.targetKey) || null
    }

    /// The Keying menu's choices: off, and each way the selected device
    /// keys, fill and key first. How the destination keys now is always
    /// there, so it can be seen and changed.
    function destBmdKeyingOptions(dest) {
        const now = state.destBmdKeying(dest)
        if (now === "")
            return []
        const device = state.destBmdDevice(dest)
        const options = [{ value: "off", label: qsTr("Off") }]
        if (now === "external" || (device && device.supportsExternalKeying))
            options.push({ value: "external", label: qsTr("Fill and key") })
        if (now === "internal" || (device && device.supportsInternalKeying))
            options.push({ value: "internal", label: qsTr("Over the card's input") })
        return options
    }

    /// The selected device keys over its input but does not send fill and
    /// key, as some do only in another profile.
    function destBmdKeysInternallyOnly(dest) {
        const device = state.destBmdKeying(dest) !== "" ? state.destBmdDevice(dest) : null
        return !!device && !!device.supportsInternalKeying && !device.supportsExternalKeying
    }

    /// The display or camera ``dest`` shows on, or what to say with none.
    function destScreenLabel(dest) {
        return dest?.screenLabel || dest?.targetKey
               || (dest?.type === "vcam" ? qsTr("No device found") : qsTr("Choose a display"))
    }

    function destConflictText(dest) {
        if (!dest || dest.enabled || !dest.conflictOutput)
            return ""
        const user = dest.conflictOutput === state.outputId ? "" : state.outputNamed(dest.conflictOutput)
        return user ? qsTr("Used by %1").arg(user) : qsTr("Used by another destination")
    }

    /// The targets a ``kind`` menu lists (see DestinationPicker), asked
    /// for again as it opens.
    function loadTargets(kind) {
        state.editor.refreshDisplays()
        state.cameras = state.editor.virtualCameras()
        if (kind === "sound")
            state.loadSoundDevices()
        if (kind === "bmd" || kind === "bmdmode") {
            state.bmdDevices = state.editor.blackmagicDevices()
            const d = state.selectedDestination()
            state.bmdModes = d && d.targetKey ? state.editor.blackmagicModes(d.targetKey) : []
        }
    }

    /// Probe the NDI and Blackmagic runtimes again: NDI may have been
    /// installed since the app started (Desktop Video is found only once it
    /// restarts). Cheap when one is already loaded.
    function refreshRuntimes() {
        if (!state.editor)
            return
        state.ndiRuntime = state.editor.refreshNdiRuntime()
        state.bmdRuntime = state.editor.refreshBmdRuntime()
        state.loadDestTypes()
    }

    readonly property Connections destinationsWatch: Connections {
        target: state.editor
        function onChanged() {
            if (!state.shown)
                return
            if (state.editing)
                state.changedWhileEditing = true
            else
                state.reloadList()
        }
        function onStatusChanged() {
            if (state.shown)
                state.reloadStatus()
        }
        function onStreamCodecsReady() {
            if (state.shown)
                state.loadStreamCodecs()
        }
    }
}
