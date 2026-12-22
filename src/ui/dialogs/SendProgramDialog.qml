pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Sending a signage program to one signage machine, over Configure Programs:
// which of the program's outputs drives each of the machine's destinations
// (set up in Settings › Signage), and which of the machine's own devices
// shows each live source the program names that wants one. Both open as
// they were last sent to it (never sent there: each destination with a
// picture takes the output in its place, in order, and a sound device the
// first output), and are kept for the program on the
// machine as it is sent, so the next Send and automatic sending show it the
// same way. Replacing what another computer sent it says so first.
AppDialog {
    id: root
    objectName: "sendProgramDialog"

    required property SignageMachinesController machines
    property var programId: -1
    property string programName: ""
    /// The machine: its id, and as ``SignageMachinesController.all`` lists it
    /// now (what another computer sends it meanwhile is said); null for none.
    property string machineId: ""
    readonly property var machine: root.machines
                                   ? root.machines.all.find(m => m.machine === root.machineId) || null : null
    // Removed from the library meanwhile: nothing to send to.
    onMachineChanged: if (root.machine === null) root.close()
    /// ``SignageMachinesController.sendPlan``, read as it opens.
    property var plan: ({ outputs: [], destinations: [], sources: [], sourceChoices: [] })
    /// The output picked for each destination, by destination id ("" for
    /// none); the device picked for each live source, by key, as
    /// "kind\nname" ("" for none).
    property var routes: ({})
    property var live: ({})

    /// Sent, or why not.
    signal reported(string error)

    readonly property var outputOptions: {
        const out = [{ value: "", label: qsTr("Nothing") }]
        for (const o of root.plan.outputs)
            out.push({ value: o.id, label: o.name })
        return out
    }
    readonly property bool anyRouted: root.plan.destinations.some(d => !!root.routes[d.id])

    /// Send program ``id`` (called ``name``) to ``machine``, the id of a
    /// machine listed.
    function openFor(id, name, machine) {
        root.programId = id
        root.programName = name
        root.machineId = machine
        root.plan = Object.assign({ outputs: [], destinations: [], sources: [], sourceChoices: [] },
                                  root.machines.sendPlan(id, machine))
        const routes = {}
        for (const d of root.plan.destinations)
            routes[d.id] = d.output
        root.routes = routes
        const live = {}
        for (const s of root.plan.sources)
            live[s.key] = s.mapped ? s.mapped.kind + "\n" + s.mapped.name : ""
        root.live = live
        root.open = true
    }

    /// What sending to ``m``, a machine listed, replaces, in words, when
    /// another computer sent what it was sent last; empty otherwise.
    function replaceText(m) {
        if (!m || !m.sent || m.sent.stop || m.sent.mine)
            return ""
        const p = m.sent
        const name = p.gone ? qsTr("a program since deleted") : "“" + p.name + "”"
        const who = p.fromName.length ? p.fromName : qsTr("another computer")
        const when = DateText.momentText(p.sentAt)
        return qsTr("It plays the version of %1 that %2 sent on %3, which this replaces.")
               .arg(name).arg(who).arg(when)
    }

    title: root.machine ? qsTr("Send “%1” to %2").arg(root.programName).arg(root.machine.name)
                        : qsTr("Send")
    blurb: {
        const replaced = root.replaceText(root.machine)
        const text = qsTr("Pick the output each of the machine’s destinations shows.")
        return replaced.length ? text + " " + replaced : text
    }
    acceptLabel: qsTr("Send")
    acceptEnabled: root.anyRouted
    onAccepted: {
        const routes = {}
        for (const d of root.plan.destinations)
            routes[d.id] = root.routes[d.id] || ""
        const live = {}
        for (const s of root.plan.sources) {
            const v = root.live[s.key] || ""
            const at = v.indexOf("\n")
            live[s.key] = at < 0 ? { kind: "", name: "" } : { kind: v.slice(0, at), name: v.slice(at + 1) }
        }
        root.reported(root.machines.send(root.programId, root.machineId, routes, live))
    }

    GroupList {
        Layout.fillWidth: true
        visible: root.plan.destinations.length > 0

        Repeater {
            model: root.plan.destinations

            delegate: SettingRow {
                id: destRow
                objectName: "sendDestinationRow"
                required property var modelData
                label: destRow.modelData.type === "ndi" ? qsTr("%1 (NDI)").arg(destRow.modelData.name)
                     : destRow.modelData.type === "bmd" ? qsTr("%1 (DeckLink)").arg(destRow.modelData.name)
                     : destRow.modelData.type === "srt" ? qsTr("%1 (SRT)").arg(destRow.modelData.name)
                     : destRow.modelData.type === "audio" ? qsTr("%1 (sound device)").arg(destRow.modelData.name)
                     : String(destRow.modelData.name)

                OptionField {
                    objectName: "sendDestinationOutput"
                    implicitWidth: Style.fieldLongW
                    options: root.outputOptions
                    value: root.routes[destRow.modelData.id] || ""
                    onPicked: function (value) {
                        const next = Object.assign({}, root.routes)
                        next[destRow.modelData.id] = value
                        root.routes = next
                    }
                }
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: root.plan.destinations.length === 0
        wrapMode: Text.WordWrap
        text: qsTr("The machine has no destinations yet. Add its screens and other destinations "
                   + "in Settings › Signage, with Edit.")
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }

    // The live sources the machine shows with a device of its own.
    GroupHeading {
        Layout.fillWidth: true
        visible: root.plan.sources.length > 0
        text: qsTr("Device-specific live")
    }
    GroupList {
        Layout.fillWidth: true
        visible: root.plan.sources.length > 0

        Repeater {
            model: root.plan.sources

            delegate: SettingRow {
                id: sourceRow
                objectName: "sendSourceRow"
                required property var modelData
                label: String(sourceRow.modelData.name)
                readonly property string shown: root.live[sourceRow.modelData.key] || ""

                OptionField {
                    objectName: "sendSourceDevice"
                    implicitWidth: Style.fieldLongW
                    options: {
                        const out = [{ value: "", label: qsTr("Nothing") }]
                        for (const c of root.plan.sourceChoices)
                            out.push({ value: c.kind + "\n" + c.name, label: c.label })
                        // What it showed, even if the machine no longer says it has it.
                        if (sourceRow.shown.length && !out.some(o => o.value === sourceRow.shown))
                            out.push({ value: sourceRow.shown, label: sourceRow.shown.split("\n")[1] })
                        return out
                    }
                    value: sourceRow.shown
                    onPicked: function (value) {
                        const next = Object.assign({}, root.live)
                        next[sourceRow.modelData.key] = value
                        root.live = next
                    }
                }
            }
        }
    }
}
