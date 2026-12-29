pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/Reorder.js" as Reorder

// What else a rundown row does as it is played: each action plays another
// item or section, clears a stack, works a timer or a stack's video or audio,
// blanks or freezes what the outputs show, sends the stage message, sets a level
// or mute of the Audio Mixer, or turns a stack or content type on or off on an
// output. A section's run as it starts, or for its header alone.
AppDialog {
    id: root

    saves: true

    required property ShowConsole show
    property var itemId: -1
    /// The row is a section's header.
    property bool section: false
    /// The actions as edited: ``[{type, kind, target, shown, seconds, gainDb,
    /// headerOnly}]``, as RundownController.itemActions lists them, each "" (or
    /// none) until chosen, ``seconds`` below 0 or none, and ``gainDb`` NaN or none.
    property var draft: []
    /// The row picked; -1 for none.
    property int picked: -1
    readonly property int typeW: 130
    readonly property int kindW: 150
    readonly property int whenW: 140
    readonly property int timeW: 74
    readonly property int levelW: 82
    /// What an action works on.
    readonly property var types: [{ value: "item", label: qsTr("Item"), icon: "list" },
                                  { value: "stack", label: qsTr("Stack"), icon: "layers" },
                                  { value: "output", label: qsTr("Output"), icon: "display" },
                                  { value: "all", label: qsTr("All outputs"), icon: "display" },
                                  { value: "message", label: qsTr("Message"), icon: "message" },
                                  { value: "timer", label: qsTr("Timer"), icon: "timer" },
                                  { value: "media", label: qsTr("Media"), icon: "play" },
                                  { value: "mixer", label: qsTr("Audio Mixer"), icon: "sliders" }]
    readonly property var displayKinds: [{ value: "blank", label: qsTr("Blank") },
                                         { value: "unblank", label: qsTr("Unblank") },
                                         { value: "freeze", label: qsTr("Freeze") },
                                         { value: "unfreeze", label: qsTr("Unfreeze") }]
    /// What each type can do.
    readonly property var kinds: ({
        item: [{ value: "play", label: qsTr("Play") }],
        stack: [{ value: "clear", label: qsTr("Clear") }].concat(root.displayKinds),
        output: root.displayKinds.concat([{ value: "show_stack", label: qsTr("Turn on stack") },
                                          { value: "hide_stack", label: qsTr("Turn off stack") },
                                          { value: "show_content", label: qsTr("Turn on content") },
                                          { value: "hide_content", label: qsTr("Turn off content") }]),
        all: root.displayKinds,
        message: [{ value: "send", label: qsTr("Send") },
                  { value: "clear", label: qsTr("Clear") }],
        timer: [{ value: "start_timer", label: qsTr("Start") },
                { value: "pause_timer", label: qsTr("Pause") },
                { value: "reset_timer", label: qsTr("Reset") }],
        media: [{ value: "play_media", label: qsTr("Play") },
                { value: "pause_media", label: qsTr("Pause") },
                { value: "restart_media", label: qsTr("Restart") },
                { value: "seek_media", label: qsTr("Go to") },
                { value: "skip_forward", label: qsTr("Skip forward") },
                { value: "skip_back", label: qsTr("Skip back") }],
        mixer: [{ value: "level", label: qsTr("Set level") },
                { value: "mute", label: qsTr("Mute") },
                { value: "unmute", label: qsTr("Unmute") }]
    })
    /// When a section's runs, by its ``headerOnly``.
    readonly property var whens: [{ value: false, label: qsTr("Section starts") },
                                  { value: true, label: qsTr("Header only") }]
    /// What each type can name, as OptionField lists it.
    property var targets: ({})

    /// Why the actions were refused. The card has closed by then, so the
    /// panel shows it.
    signal failed(string message)

    title: qsTr("Actions")
    acceptLabel: qsTr("Save")
    acceptEnabled: root.draft.every(root.finished)
    cardWidth: Style.modalWidestW + (root.section ? root.whenW : 0)

    function openFor(which) {
        const found = root.show.rundown.itemActions(which)
        if (!found.actions)
            return
        root.itemId = which
        const timers = found.timers.map(timer => ({
            value: timer.id,
            label: timer.ofService ? qsTr("%1 (service)").arg(timer.name) : timer.name,
            icon: "timer"
        }))
        const named = list => list.map(one => ({ value: one.id, label: one.name, icon: one.icon, own: one.own }))
        root.targets = {
            item: found.rows.map(row => ({
                value: row.id,
                label: row.number > 0 ? qsTr("%1. %2").arg(row.number).arg(row.title) : row.title,
                icon: ContentTypes.of(row.itemType)?.icon ?? row.itemType
            })),
            stack: named(found.stacks),
            output: named(found.outputs),
            timer: timers,
            media: named(found.stacks),
            mixer: found.strips.map(strip => ({
                value: strip.id,
                label: strip.ofOutput ? qsTr("%1 (output)").arg(strip.name) : strip.name,
                icon: strip.icon
            }))
        }
        root.section = found.section
        root.draft = found.actions
        root.picked = root.draft.length ? 0 : -1
        root.open = true
    }

    /// What ``action`` can name.
    function targetsOf(action) {
        const own = action.type === "media" || (action.type === "stack" && ["clear", "freeze"].includes(action.kind))
        return (root.targets[action.type] ?? []).filter(one => !own || !one.own)
    }

    function takesTarget(action) {
        return action.type !== "all" && !(action.type === "message" && action.kind === "clear")
    }

    /// What ``action`` can turn on or off on its output; empty for any that
    /// does neither.
    function shownOf(action) {
        return ["show_stack", "hide_stack"].includes(action.kind) ? root.targets.stack ?? []
             : ["show_content", "hide_content"].includes(action.kind)
               ? ContentTypes.items.map(type => ({ value: type.key, label: type.label, icon: type.icon }))
             : []
    }

    /// It goes to a time, or skips by one.
    function takesTime(action) {
        return ["seek_media", "skip_forward", "skip_back"].includes(action.kind)
    }

    function takesLevel(action) {
        return action.type === "mixer" && action.kind === "level"
    }

    function finished(action) {
        return action.kind.length > 0 && (!root.takesTarget(action) || action.target.trim().length > 0)
            && (!root.takesLevel(action) || Number.isFinite(action.gainDb))
            && (!root.shownOf(action).length || (action.shown ?? "").length > 0)
            && (!root.takesTime(action) || action.seconds >= (action.kind === "seek_media" ? 0 : 1))
    }

    /// Give action ``index`` these ``fields``; the rest stay.
    function change(index, fields) {
        root.draft = root.draft.map((kept, i) => i === index ? Object.assign({}, kept, fields) : kept)
    }

    /// The kind stays if ``type`` has it too, and is chosen if it has no other.
    function chooseType(index, type) {
        if (type === root.draft[index].type)
            return
        const offered = root.kinds[type]
        const same = offered.find(one => one.value === root.draft[index].kind)
        const kind = (same ?? (offered.length === 1 ? offered[0] : null))?.value ?? ""
        root.change(index, { type: type, kind: kind, target: "", shown: "" })
    }

    /// The target stays unless ``kind`` cannot have it.
    function chooseKind(index, kind) {
        const next = Object.assign({}, root.draft[index], { kind: kind })
        if (next.type !== "message" && !root.targetsOf(next).some(one => one.value === next.target))
            next.target = ""
        // Nor does what it turns on or off, from a stack to a content type.
        if (!root.shownOf(next).some(one => one.value === next.shown))
            next.shown = ""
        root.change(index, next)
    }

    function chooseTarget(index, target) {
        root.change(index, { target: target })
    }

    function add() {
        root.draft = root.draft.concat([{ type: "", kind: "", target: "", seconds: -1, gainDb: NaN, headerOnly: false }])
        root.pick(root.draft.length - 1)
    }

    function pick(index) {
        root.picked = index
        actionList.positionViewAtIndex(index, ListView.Contain)
    }

    function removePicked() {
        root.draft = root.draft.filter((_, i) => i !== root.picked)
        root.picked = Math.min(root.picked, root.draft.length - 1)
    }

    /// Move the picked action ``step`` rows (-1 up, 1 down).
    function movePicked(step) {
        root.draft = Reorder.moved(root.draft, root.picked, root.picked + step)
        root.pick(root.picked + step)
    }

    onAccepted: {
        const err = root.show.rundown.setItemActions(root.itemId, root.draft)
        if (err.length)
            root.failed(err)
    }

    // They take the keys, so a message is not typed on into the row that comes
    // to be where its own was.
    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        MoveButtons {
            namePrefix: "actionMove"
            takesFocus: true
            pickedIndex: root.picked
            count: root.draft.length
            onMoved: step => root.movePicked(step)
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "actionDelete"
            hint: qsTr("Delete")
            takesFocus: true
            icon: "trash"
            enabled: root.picked >= 0
            onClicked: root.removePicked()
        }
        AppButton {
            objectName: "actionNew"
            takesFocus: true
            primary: true
            label: qsTr("New")
            icon: "plus"
            onClicked: root.add()
        }
    }

    ListWell {
        Layout.preferredHeight: 264

        WellPane {
            TableHeaderBar {
                rightInset: Style.scrollGutter(actionList)
                TableColumnHead {
                    Layout.preferredWidth: Style.orderColumnW + actionList.leftMargin
                    label: qsTr("Order")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: root.typeW
                    label: qsTr("Type")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: root.kindW
                    label: qsTr("Action")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Target")
                }
                TableGroove { visible: root.section }
                TableColumnHead {
                    visible: root.section
                    Layout.preferredWidth: root.whenW + Style.scrollGap
                    label: qsTr("When")
                }
            }

            WellList {
                id: actionList
                // By number, so a change in one row does not remake them all.
                model: root.draft.length
                emptyTitle: qsTr("No actions")

                delegate: TableRow {
                    id: line
                    required property int index
                    readonly property var action: root.draft[line.index] ?? { type: "", kind: "", target: "", seconds: -1, gainDb: NaN, headerOnly: false }

                    implicitHeight: Style.groupRowH
                    selected: root.picked === line.index
                    onClicked: root.picked = line.index

                    TableTextCell {
                        Layout.preferredWidth: Style.orderColumnW
                        text: qsTr("#%1").arg(line.index + 1)
                        ink: Style.textSoft
                        centered: true
                    }
                    TableGroove {}
                    OptionField {
                        objectName: "actionType"
                        Layout.preferredWidth: root.typeW - 2 * Layout.leftMargin
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Type")
                        options: root.types
                        value: line.action.type
                        emptyText: qsTr("Choose…")
                        onPressed: root.picked = line.index
                        onPicked: type => root.chooseType(line.index, type)
                    }
                    TableGroove {}
                    OptionField {
                        objectName: "actionKind"
                        Layout.preferredWidth: root.kindW - 2 * Layout.leftMargin
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Action")
                        options: root.kinds[line.action.type] ?? []
                        value: line.action.kind
                        emptyText: line.action.type ? qsTr("Choose…") : ""
                        onPressed: root.picked = line.index
                        onPicked: kind => root.chooseKind(line.index, kind)
                    }
                    TableGroove {}
                    DialogField {
                        objectName: "actionMessage"
                        visible: line.action.type === "message" && root.takesTarget(line.action)
                        Layout.fillWidth: true
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Message")
                        placeholder: qsTr("Type a message")
                        maximumLength: root.show.live.longestMessage
                        text: visible ? line.action.target : ""
                        // Hidden, it would still hear the keys.
                        onVisibleChanged: {
                            if (!visible)
                                clearFocus()
                        }
                        onInputFocusedChanged: {
                            if (inputFocused)
                                root.picked = line.index
                        }
                        onEdited: text => root.chooseTarget(line.index, text)
                        onSubmitted: root.submit()
                    }
                    OptionField {
                        objectName: "actionTarget"
                        visible: line.action.type !== "message" && root.takesTarget(line.action)
                        Layout.fillWidth: true
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Target")
                        options: root.targetsOf(line.action)
                        value: line.action.target
                        emptyText: !line.action.type ? "" : options.length ? qsTr("Choose…") : qsTr("None to choose")
                        onPressed: root.picked = line.index
                        onPicked: target => root.chooseTarget(line.index, target)
                    }
                    OptionField {
                        objectName: "actionShown"
                        visible: options.length > 0
                        Layout.fillWidth: true
                        Layout.rightMargin: 6
                        accessibleName: line.action.kind.endsWith("_stack") ? qsTr("Stack") : qsTr("Content")
                        options: root.shownOf(line.action)
                        value: line.action.shown
                        emptyText: qsTr("Choose…")
                        onPressed: root.picked = line.index
                        onPicked: shown => root.change(line.index, { shown: shown })
                    }
                    DialogField {
                        objectName: "actionTime"
                        visible: root.takesTime(line.action)
                        Layout.preferredWidth: root.timeW
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Time")
                        placeholder: "0:00"
                        text: visible && line.action.seconds >= 0 ? root.show.rundown.mediaTimeText(line.action.seconds) : ""
                        onVisibleChanged: {
                            if (!visible)
                                clearFocus()
                        }
                        onInputFocusedChanged: {
                            if (inputFocused)
                                root.picked = line.index
                        }
                        onEdited: text => root.change(line.index, { seconds: root.show.rundown.parseMediaTime(text) })
                        onSubmitted: root.submit()
                    }
                    DialogField {
                        objectName: "actionLevel"
                        visible: root.takesLevel(line.action)
                        Layout.preferredWidth: root.levelW
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Level")
                        placeholder: "−12.0 dB"
                        text: visible && Number.isFinite(line.action.gainDb) ? root.show.mixer.levelText(line.action.gainDb) : ""
                        onVisibleChanged: {
                            if (!visible)
                                clearFocus()
                        }
                        onInputFocusedChanged: {
                            if (inputFocused)
                                root.picked = line.index
                        }
                        onEdited: text => root.change(line.index, { gainDb: root.show.mixer.parseLevel(text) })
                        onSubmitted: root.submit()
                    }
                    // Keeps the columns' widths where there is no target.
                    Item {
                        visible: !root.takesTarget(line.action)
                        Layout.fillWidth: true
                    }
                    TableGroove { visible: root.section }
                    OptionField {
                        objectName: "actionWhen"
                        visible: root.section
                        Layout.preferredWidth: root.whenW - 2 * Layout.leftMargin
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("When")
                        options: root.whens
                        value: line.action.headerOnly
                        onPressed: root.picked = line.index
                        onPicked: headerOnly => root.change(line.index, { headerOnly: headerOnly })
                    }
                }
            }
        }
    }
}
