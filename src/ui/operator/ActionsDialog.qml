pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// What else a rundown row does as it is played: each action plays another
// item or section, or clears a stack.
AppDialog {
    id: root

    required property ShowConsole show
    property var itemId: -1
    /// The actions as edited: ``[{kind: "play" | "clear", target}]``, either
    /// "" until chosen.
    property var draft: []
    /// The row picked; -1 for none.
    property int picked: -1
    readonly property int kindW: 130
    readonly property var kinds: [{ value: "play", label: qsTr("Play") },
                                  { value: "clear", label: qsTr("Clear") }]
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
        if (!root.show)
            return
        const found = root.show.rundown.itemActions(which)
        if (!found.actions)
            return
        root.itemId = which
        root.targets = {
            play: found.rows.map(row => ({
                value: row.id,
                label: row.number > 0 ? qsTr("%1. %2").arg(row.number).arg(row.title) : row.title,
                icon: ContentTypes.of(row.itemType)?.icon ?? row.itemType
            })),
            clear: found.stacks.map(stack => ({ value: stack.id, label: stack.name, icon: stack.icon }))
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

    /// Pick row ``index``, scrolled into sight.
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
        const next = root.draft.slice()
        const moved = next.splice(root.picked, 1)[0]
        next.splice(root.picked + step, 0, moved)
        root.draft = next
        root.pick(root.picked + step)
    }

    onAccepted: {
        if (!root.show)
            return
        const err = root.show.rundown.setItemActions(root.itemId, root.draft)
        if (err.length)
            root.failed(err)
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        AppButton {
            objectName: "actionMoveUp"
            hint: qsTr("Move up")
            size: "control"
            iconSource: Icons.url("up", ink)
            enabled: root.picked > 0
            onClicked: root.movePicked(-1)
        }
        AppButton {
            objectName: "actionMoveDown"
            hint: qsTr("Move down")
            size: "control"
            iconSource: Icons.url("down", ink)
            enabled: root.picked >= 0 && root.picked < root.draft.length - 1
            onClicked: root.movePicked(1)
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "actionDelete"
            hint: qsTr("Delete")
            size: "control"
            iconSource: Icons.url("trash", ink)
            enabled: root.picked >= 0
            onClicked: root.removePicked()
        }
        AppButton {
            objectName: "actionNew"
            size: "control"
            primary: true
            label: qsTr("New")
            iconSource: Icons.url("plus", ink)
            onClicked: root.add()
        }
    }

    ListWell {
        Layout.fillWidth: true
        Layout.preferredHeight: 220

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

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
                    label: qsTr("Item or stack")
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
                            if (kind !== line.kind)
                                root.change(line.index, { kind: kind, target: "" })
                        }
                    }
                    TableGroove {}
                    OptionField {
                        objectName: "actionTarget"
                        Layout.fillWidth: true
                        Layout.leftMargin: 6
                        Layout.rightMargin: 6
                        accessibleName: qsTr("Item or stack")
                        options: root.targets[line.kind] ?? []
                        value: line.action.target
                        emptyText: line.kind === "play" ? qsTr("Choose an item…")
                                 : line.kind === "clear" ? qsTr("Choose a stack…") : ""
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
