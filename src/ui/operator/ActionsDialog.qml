pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/Reorder.js" as Reorder

// What else a rundown row does as it is played: each action plays another
// item or section, clears a stack, or works a timer.
AppDialog {
    id: root

    required property ShowConsole show
    property var itemId: -1
    /// The actions as edited: ``[{kind, target}]``, kind one of ``kinds``,
    /// either "" until chosen.
    property var draft: []
    /// The row picked; -1 for none.
    property int picked: -1
    readonly property int kindW: 130
    readonly property var kinds: [{ value: "play", label: qsTr("Play") },
                                  { value: "clear", label: qsTr("Clear") },
                                  { value: "start_timer", label: qsTr("Start timer") },
                                  { value: "pause_timer", label: qsTr("Pause timer") },
                                  { value: "reset_timer", label: qsTr("Reset timer") }]
    /// What each kind can name, as OptionField lists it.
    property var targets: ({})

    /// Why the actions were refused. The card has closed by then, so the
    /// panel shows it.
    signal failed(string message)

    title: qsTr("Actions")
    acceptLabel: qsTr("Save")
    acceptEnabled: root.draft.every(action => action.target.length > 0)
    cardWidth: Style.modalWideW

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
        root.targets = {
            play: found.rows.map(row => ({
                value: row.id,
                label: row.number > 0 ? qsTr("%1. %2").arg(row.number).arg(row.title) : row.title,
                icon: ContentTypes.of(row.itemType)?.icon ?? row.itemType
            })),
            clear: found.stacks.map(stack => ({ value: stack.id, label: stack.name, icon: stack.icon })),
            start_timer: timers,
            pause_timer: timers,
            reset_timer: timers
        }
        root.draft = found.actions
        root.picked = root.draft.length ? 0 : -1
        root.open = true
    }

    function change(index, action) {
        root.draft = root.draft.map((kept, i) => i === index ? action : kept)
    }

    function add() {
        root.draft = root.draft.concat([{ kind: "", target: "" }])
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

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        MoveButtons {
            namePrefix: "actionMove"
            pickedIndex: root.picked
            count: root.draft.length
            onMoved: step => root.movePicked(step)
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "actionDelete"
            hint: qsTr("Delete")
            icon: "trash"
            enabled: root.picked >= 0
            onClicked: root.removePicked()
        }
        AppButton {
            objectName: "actionNew"
            primary: true
            label: qsTr("New")
            icon: "plus"
            onClicked: root.add()
        }
    }

    ListWell {
        Layout.preferredHeight: 220

        WellPane {
            TableHeaderBar {
                rightInset: Style.scrollGutter(actionList)
                TableColumnHead {
                    Layout.preferredWidth: Style.orderColumnW + actionList.leftMargin
                    label: qsTr("Order")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: root.kindW
                    label: qsTr("Action")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Item, stack or timer")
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
                    readonly property var action: root.draft[line.index] ?? { kind: "", target: "" }
                    readonly property string kind: line.action.kind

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
                        objectName: "actionKind"
                        Layout.preferredWidth: root.kindW - 2 * Layout.leftMargin
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Action")
                        options: root.kinds
                        value: line.kind
                        emptyText: qsTr("Choose…")
                        onPressed: root.picked = line.index
                        onPicked: function (kind) {
                            // From one kind of timer action to another, the timer stays.
                            const same = root.targets[kind] === root.targets[line.kind]
                            root.change(line.index, { kind: kind, target: same ? line.action.target : "" })
                        }
                    }
                    TableGroove {}
                    OptionField {
                        objectName: "actionTarget"
                        Layout.fillWidth: true
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Item, stack or timer")
                        options: root.targets[line.kind] ?? []
                        value: line.action.target
                        emptyText: line.kind === "play" ? qsTr("Choose an item…")
                                 : line.kind === "clear" ? qsTr("Choose a stack…")
                                 : line.kind === "" ? ""
                                 : options.length ? qsTr("Choose a timer…") : qsTr("No timers to choose")
                        onPressed: root.picked = line.index
                        onPicked: function (target) {
                            root.change(line.index, { kind: line.kind, target: target })
                        }
                    }
                }
            }
        }
    }
}
