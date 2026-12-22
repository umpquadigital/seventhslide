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
    /// Its display name: what "used by" labels say for it.
    property string outputName: ""
    /// The destinations run here: Live, the NDI transport and a closed
    /// window are theirs (DestinationEditor.local).
    readonly property bool local: !!state.editor && state.editor.local
    /// The table is on screen: the list follows its editor while it is.
    property bool shown: false
    /// A setter's change is with the editor (``edit``): the ``changed`` the
    /// editor sends meanwhile is answered by the setter's own reload.
    property bool editing: false
    /// The editor said it changed during the last ``edit``, while shown.
    property bool changedWhileEditing: false
    /// The output's canvas in pixels (as General has it, saved or not): the
    /// size a destination matches, or scales down from. A machine's, driven by
    /// whichever output a program sends it, take a usual one's.
    property int canvasW: 1920
    property int canvasH: 1080

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    /// Removing destination ``id`` asks first: the table shows ``message``
    /// and, accepted, calls ``removeDestination``.
    signal removeAsked(string id, string message)

    property var destinations: []
    /// The destination whose settings show, or "" when there is none.
    property string selectedDestId: ""
    property var ndiRuntime: ({ available: false, version: "", path: "", message: "" })
    property var bmdRuntime: ({ available: false, installed: false, version: "", path: "", message: "",
                                 deviceCount: 0 })
    /// What each kind of destination is on the editor's computer now
    /// (``editor.types()``), read again with the runtimes as the
    /// editor opens and as the New menu does (``refreshRuntimes``): a runtime
    /// installed meanwhile shows.
    property var destTypes: []
    property var bmdDevices: []
    property var bmdModes: []
    property var cameras: []
    /// What the selected display's, window's or sound device's sound can
    /// play on ({key, label, suggested}), a display's or window's none first.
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

    /// What destinations can go to: this computer's displays, virtual
    /// cameras, Blackmagic devices and NDI runtime, probed now; a machine's
    /// as it last said.
    function loadDevices() {
        state.editor.refreshDisplays()
        state.cameras = state.editor.virtualCameras() || []
        state.bmdDevices = state.editor.blackmagicDevices() || []
        state.ndiRuntime = state.editor.ndiRuntimeInfo() || state.ndiRuntime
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
        const list = state.editor.list(state.outputId) || []
        state.destinations = list
        // The selection stays while it exists; otherwise the first shows, so
        // the settings beside the list are never empty while there is one.
        if (!list.some(function (d) { return d.id === state.selectedDestId }))
            state.selectedDestId = list.length ? list[0].id : ""
        // A display's sound devices: this computer's once, as listing them
        // asks the sound system, and this runs after every change; a
        // machine's as it says it has them now.
        const shown = state.selectedDestination()
        if (state.destHasSoundDevice(shown) && (!state.local || state.soundDevices.length === 0))
            state.loadSoundDevices()
        state.loadStreamCodecs()
    }

    /// The list again, for what running destinations report (receivers, a
    /// stream's connection): nothing else is asked for.
    function reloadStatus() {
        if (state.editor && state.outputId)
            state.destinations = state.editor.list(state.outputId) || []
    }

    /// The codecs an SRT stream can use, once one shows. Empty while this
    /// computer's encoders are being tried; asked again when they are known.
    function loadStreamCodecs() {
        const shown = state.selectedDestination()
        if (state.editor && shown && shown.type === "srt" && state.streamCodecs.length === 0)
            state.streamCodecs = state.editor.streamCodecs() || []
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
        state.soundDevices = state.editor && state.destHasSoundDevice(dest)
                             ? (state.editor.soundDevices(dest.id) || []) : []
    }

    /// ``dest``'s sound plays on a device of its own (a display's or
    /// window's, or a sound device's), rather than sent with its picture.
    function destHasSoundDevice(dest) {
        return !!dest && (dest.type === "display" || dest.type === "window" || dest.type === "audio")
    }

    function setDestinationAudioDevice(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.edit(() => state.editor.setAudioDevice(id, key)))
    }

    function setDestinationSoundDevice(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.editor.setSoundDevice(id, key))
    }

    /// A device picked from the sound menu, for any destination with one.
    function pickSoundDevice(id, key) {
        const dest = state.destinationById(id)
        return dest && dest.type === "audio" ? state.setDestinationSoundDevice(id, key)
                                             : state.setDestinationAudioDevice(id, key)
    }

    /// Change ``id``'s channels, mono or delay (its row's ``sound`` names).
    function setDestinationSoundLayout(id, changes) {
        if (!state.editor || !id)
            return
        const err = state.editor.setSoundLayout(id, changes)
        state.reported(err)
        state.reloadList()
    }

    function selectedDestination() {
        return state.destinationById(state.selectedDestId)
    }

    /// The destination ``id`` as last loaded, or null.
    function destinationById(id) {
        const list = state.destinations
        for (let i = 0; i < list.length; ++i) {
            if (list[i].id === id)
                return list[i]
        }
        return null
    }

    /// What ``dest`` is called (its name, as the registry gives it), else
    /// where it shows.
    function destTitle(dest) {
        if (!dest)
            return ""
        const n = dest.name ? String(dest.name).trim() : ""
        return n.length ? n : state.destScreenLabel(dest)
    }

    /// An unknown type is named and drawn as a display.
    function destTypeLabel(type) {
        return String(DestinationText.kind(type).label)
    }

    function destTypeIcon(type) {
        return String(DestinationText.kind(type).icon)
    }

    function destTypeAvailable(type) {
        const info = state.destTypeInfo(type)
        return info ? !!info.available : type === "display"
    }

    /// The row for ``type`` from editor.types() ({type, label, hint, icon,
    /// available, built, unavailable}), or null.
    function destTypeInfo(type) {
        const raw = state.destTypes
        for (let i = 0; i < raw.length; ++i) {
            if (raw[i].type === type)
                return raw[i]
        }
        return null
    }

    /// Read what each kind of destination is on the editor's computer again.
    function loadDestTypes() {
        const next = state.editor ? (state.editor.types() || []) : []
        // Unchanged, the New menu keeps its rows.
        if (JSON.stringify(next) !== JSON.stringify(state.destTypes))
            state.destTypes = next
    }

    /// The types the "add destination" menu offers, in its order: those
    /// this system can have at all (no virtual camera off Linux), or every
    /// kind until the editor has said.
    function destAddChoices() {
        const types = state.destTypes.length ? state.destTypes : DestinationText.kinds()
        return types.filter(t => t.built !== false)
    }

    /// Run ``change()``, an editor call that changes a destination, with
    /// ``editing`` set; return what it returns.
    function edit(change) {
        const outer = state.editing
        if (!outer)
            state.changedWhileEditing = false
        state.editing = true
        try {
            return change()
        } finally {
            state.editing = outer
        }
    }

    /// The list again after a change that may have been refused (``err``):
    /// when it was taken, or when the host changed all the same.
    function reloadIfChanged(err) {
        if (!err.length || state.changedWhileEditing)
            state.reloadList()
    }

    function addDestination(type) {
        if (!state.editor || !state.destTypeAvailable(type))
            return
        const result = state.edit(() => state.editor.add(state.outputId, type))
        if (result && result.error) {
            state.reported(result.error)
            state.reloadIfChanged(result.error)
            return
        }
        state.reported("")
        if (result && result.id)
            state.selectedDestId = result.id
        state.reloadList()
    }

    // --- Changing a destination ---
    // Each setter sends one change (``edit``) and shows its result (an empty
    // result clears the last error); an accepted change reloads the list
    // (not the devices) once, so the inspector matches the host.
    // tests/test_ui_destinations.cpp pins each.
    //   - A target picked from a menu (screen, camera, Blackmagic device or
    //     mode, sound device) says whether it was taken, and the menu closes
    //     once it was. A refusal leaves it open, with the reason shown, to
    //     pick another; nothing reloads unless the host changed all the same
    //     (a destination that could not start is switched off).
    //   - A refused rename, move or remove also reloads only when the host
    //     changed, so the field keeps what was typed.
    //   - Enabled, NDI name, alpha, audio and format reload either way.
    // An accepted remove also drops the selection.

    /// The result of a target picked from a menu (see above): whether it was
    /// taken.
    function applyDestPick(err) {
        state.reported(err)
        state.reloadIfChanged(err)
        return !err.length
    }

    function askRemoveDestination(id) {
        const dest = state.destinations.find(function (d) { return d.id === id })
        if (dest)
            state.removeAsked(id, qsTr("Remove the destination “%1” and its settings?")
                                  .arg(state.destTitle(dest)))
    }

    function removeDestination(id) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.remove(id))
        state.reported(err)
        if (!err.length && state.selectedDestId === id)
            state.selectedDestId = ""
        state.reloadIfChanged(err)
    }

    /// Destination ``id`` has a neighbour to pass ``step`` (-1 up, 1 down).
    function canMoveDestination(id, step) {
        const at = state.destinations.findIndex(function (d) { return d.id === id })
        return at >= 0 && at + step >= 0 && at + step < state.destinations.length
    }

    /// The position of destination ``id`` in the list, or -1.
    function destinationIndex(id) {
        return state.destinations.findIndex(function (d) { return d.id === id })
    }

    function moveDestination(id, step) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.move(id, step))
        state.reported(err)
        state.reloadIfChanged(err)
    }

    function setDestinationName(id, name) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setName(id, name))
        state.reported(err)
        state.reloadIfChanged(err)
    }

    function setDestinationEnabled(id, enabled) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setEnabled(id, enabled))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationIgnoreLive(id, ignore) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setIgnoreLive(id, ignore))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationKeepAspect(id, keep) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setKeepAspect(id, keep))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationNdiName(id, name) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setNdiName(id, name))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationAlpha(id, on) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setAlpha(id, on))
        state.reported(err)
        state.reloadList()
    }

    /// Blackmagic keying: "off", "external" or "internal".
    function setDestinationBmdKeying(id, keying) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setBmdKeying(id, keying))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationPremultiplied(id, on) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setPremultiplied(id, on))
        state.reported(err)
        state.reloadList()
    }

    /// This computer's NDI transport, a session.ndiTransport key: every NDI
    /// source's.
    function setNdiTransport(transport) {
        if (state.session)
            state.reported(state.session.setNdiTransport(transport))
    }

    function setDestinationAudio(id, on) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setAudio(id, on))
        state.reported(err)
        state.reloadList()
    }

    function setDestinationScreen(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.edit(() => state.editor.setScreen(id, key)))
    }

    function setDestinationBmdDevice(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.edit(() => state.editor.setBmdDevice(id, key)))
    }

    function setDestinationBmdMode(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.edit(() => state.editor.setBmdMode(id, key)))
    }

    function setDestinationCamera(id, key) {
        if (!state.editor || !id)
            return false
        return state.applyDestPick(state.edit(() => state.editor.setCamera(id, key)))
    }

    // --- A destination's format ---
    // A destination is drawn as the output is, or (not matching it) no
    // taller than a height picked, in the same shape: never larger, as there
    // is nothing more to send. An NDI source can instead carry the sound
    // alone. Not Blackmagic: its video mode decides its format. The host
    // keeps each destination's (maxHeight, video) and applies it live.

    /// The destination can be given a size of its own.
    function destSizable(dest) {
        return !!dest && !!dest.sizable
    }

    /// The sizes a destination can be drawn at, largest first ({w, h, label}):
    /// the output's, then the usual heights under it in its shape.
    function destSizeOptions() {
        const rows = state.editor
                ? (state.editor.sizeOptions(state.canvasW, state.canvasH) || [])
                : []
        return rows.map(function (r) {
            return { w: r.w, h: r.h, label: qsTr("%1p").arg(r.h) }
        })
    }

    function destMatchesOutput(dest) {
        return !dest || !(dest.maxHeight > 0) && dest.video !== false
    }

    /// The size ``dest`` is drawn at: the output's, or the tallest option no
    /// taller than its own (the canvas may have shrunk since it was picked).
    function destSize(dest) {
        const options = state.destSizeOptions()
        if (!options.length)
            return null
        if (!dest || !(dest.maxHeight > 0))
            return options[0]
        for (let i = 0; i < options.length; ++i) {
            if (options[i].h <= dest.maxHeight)
                return options[i]
        }
        return options[options.length - 1]
    }

    function destSizeText(dest) {
        if (state.destAudioOnly(dest))
            return qsTr("No video")
        const size = state.destSize(dest)
        if (!size)
            return ""
        // No width of its own: it takes its output's shape, whatever output
        // drives it.
        if (!(size.w > 0))
            return state.destMatchesOutput(dest) ? qsTr("As its output") : size.label
        return qsTr("%1 × %2").arg(size.w).arg(size.h)
    }

    /// Send ``dest``'s format to the host and show the result.
    function setDestinationFormat(id, maxHeight, video) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setFormat(id, maxHeight, video))
        state.reported(err)
        state.reloadList()
    }

    /// Draw ``id`` as its output is (``on``), or let it have a size of its
    /// own, starting from the output's.
    function setDestinationMatchesOutput(id, on) {
        state.setDestinationFormat(id, on ? 0 : state.canvasH, true)
    }

    /// ``dest`` can be sent as sound alone: an NDI source not matching the
    /// output.
    function destCanBeAudioOnly(dest) {
        return !!dest && !!dest.soundAloneCapable && !state.destMatchesOutput(dest)
    }

    function destAudioOnly(dest) {
        return !!dest && dest.video === false
    }

    /// Send ``id`` as sound alone (``on``), or with its picture again.
    function setDestinationAudioOnly(id, on) {
        const dest = state.destinationById(id)
        if (dest)
            state.setDestinationFormat(id, dest.maxHeight || state.canvasH, !on)
    }

    /// Draw ``id`` no taller than ``height``, in the output's shape.
    function setDestinationSize(id, height) {
        const dest = state.destinationById(id)
        if (dest)
            state.setDestinationFormat(id, height, dest.video !== false)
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

    /// Draw ``id`` ``rate`` times a second.
    function setDestinationFrameRate(id, rate) {
        if (!state.editor || !id)
            return
        state.reported(state.edit(() => state.editor.setFrameRate(id, rate)))
        state.reloadList()
    }

    // --- An SRT stream ---

    /// Change how SRT destination ``id`` streams: ``changes`` by its row's
    /// ``stream`` names, and "passphrase".
    function setDestinationStream(id, changes) {
        if (!state.editor || !id)
            return
        const err = state.edit(() => state.editor.setStream(id, changes))
        state.reported(err)
        state.reloadList()
    }

    /// The Video dropdown: each codec the editor's computer can encode,
    /// with the kind of encoder it would use where that is known (not a
    /// machine's).
    function streamCodecOptions() {
        const names = { h265: qsTr("H.265"), h264: qsTr("H.264") }
        const out = []
        for (let i = 0; i < state.streamCodecs.length; ++i) {
            const c = state.streamCodecs[i]
            if (c.available)
                out.push({ value: c.key, label: names[c.key] || c.key,
                           note: !c.encoder ? "" : c.hardware ? qsTr("Hardware") : qsTr("Software") })
        }
        return out
    }

    /// The Bitrate dropdown: Automatic (what it picks for the size sent),
    /// then fixed rates.
    function streamBitrateOptions(dest) {
        const size = state.destSize(dest)
        const rates = state.editor && dest && size
                ? (state.editor.streamRates(dest.id, size.w, size.h) || {}) : {}
        const mbps = function (kbps) { return (kbps / 1000).toLocaleString(Qt.locale(), "f", 1) }
        const out = [{ value: 0, label: qsTr("Automatic"),
                       note: rates.auto ? qsTr("%1 Mb/s").arg(mbps(rates.auto)) : "" }]
        const fixed = [3000, 5000, 8000, 12000, 20000, 30000]
        for (let i = 0; i < fixed.length; ++i)
            out.push({ value: fixed[i], label: qsTr("%1 Mb/s").arg(mbps(fixed[i])) })
        return out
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

    /// The stream is going: its status line reads as good news.
    function streamStatusOk(dest) {
        return !!dest && dest.streamState === "sending"
    }

    /// A destination menu entry: its name, and the output already using it
    /// when that is not this one.
    function destMenuLabel(name, assignedOutput) {
        if (assignedOutput && assignedOutput.length && assignedOutput !== state.outputName)
            return qsTr("%1 (used by %2)").arg(name).arg(assignedOutput)
        return name
    }

    function destReceiversText(dest) {
        if (!dest || dest.type !== "ndi" || !dest.live)
            return ""
        const n = dest.receivers
        if (n === undefined || n === null || n < 0)
            return ""
        if (n === 0)
            return qsTr("On the network, no receivers connected yet")
        return qsTr("%n receiver(s) connected", "", n)
    }

    function destBmdDeviceLabel(dest) {
        if (!dest)
            return ""
        for (let i = 0; i < state.bmdDevices.length; ++i) {
            if (state.bmdDevices[i].key === dest.targetKey)
                return state.bmdDevices[i].label
        }
        if (dest.targetKey && dest.targetKey.length)
            return qsTr("Not connected")
        return qsTr("Choose a device")
    }

    function destBmdModeLabel(dest) {
        if (!dest)
            return ""
        for (let i = 0; i < state.bmdModes.length; ++i) {
            if (state.bmdModes[i].key === dest.modeKey)
                return state.bmdModes[i].name
        }
        if (dest.modeName && dest.modeName.length)
            return dest.modeName
        // Empty mode is legitimate: the card picks until the operator does.
        return qsTr("Automatic")
    }

    /// A video mode in destination ``destId``'s mode menu: its name, and
    /// that it cannot be keyed when that destination is keyed.
    function destBmdModeMenuLabel(destId, mode) {
        for (let i = 0; i < state.destinations.length; ++i) {
            const d = state.destinations[i]
            if (d.id === destId && d.alpha && mode.canKey === false)
                return qsTr("%1 (cannot key)").arg(mode.name)
        }
        return mode.name
    }

    /// How a Blackmagic destination keys (its row's bmdKeying): "off",
    /// "external" (fill and key) or "internal" (over the card's input); ""
    /// for another kind.
    function destBmdKeying(dest) {
        return dest && dest.type === "bmd" ? (dest.bmdKeying || "") : ""
    }

    /// The selected Blackmagic device's row, or null.
    function destBmdDevice(dest) {
        for (let i = 0; i < state.bmdDevices.length; ++i) {
            if (dest && state.bmdDevices[i].key === dest.targetKey)
                return state.bmdDevices[i]
        }
        return null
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

    function destScreenLabel(dest) {
        if (dest && dest.type === "vcam")
            return state.destCameraLabel(dest)
        if (dest && dest.screenLabel && dest.screenLabel.length)
            return dest.screenLabel
        if (dest && dest.screenKey && dest.screenKey.length)
            return dest.screenKey
        return qsTr("Choose a display")
    }

    function destCameraLabel(dest) {
        if (dest && dest.screenLabel && dest.screenLabel.length)
            return dest.screenLabel
        if (dest && dest.screenKey && dest.screenKey.length)
            return dest.screenKey
        return qsTr("No device found")
    }

    function destConflictText(dest) {
        if (!dest || !dest.conflictOutput)
            return ""
        if (dest.conflictOutput === state.outputName)
            return qsTr("Used by another destination")
        return qsTr("Used by %1").arg(dest.conflictOutput)
    }

    /// The targets a ``kind`` menu lists (see OutputDestinationMenu), asked
    /// for again as it opens.
    function loadTargets(kind) {
        if (state.editor)
            state.editor.refreshDisplays()
        state.cameras = state.editor ? (state.editor.virtualCameras() || []) : []
        if (kind === "sound")
            state.loadSoundDevices()
        if (state.editor && (kind === "bmd" || kind === "bmdmode")) {
            state.bmdDevices = state.editor.blackmagicDevices() || []
            const d = state.selectedDestination()
            state.bmdModes = (d && d.targetKey)
                    ? (state.editor.blackmagicModes(d.targetKey) || []) : []
        }
    }

    /// Probe the NDI and Blackmagic runtimes again: NDI may have been
    /// installed since the app started (Desktop Video is found only once it
    /// restarts). Cheap when one is already loaded.
    function refreshRuntimes() {
        if (!state.editor)
            return
        state.ndiRuntime = state.editor.refreshNdiRuntime() || state.ndiRuntime
        state.bmdRuntime = state.editor.refreshBmdRuntime() || state.bmdRuntime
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
