pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../../js/Reorder.js" as Reorder

// Build: the slide's animations in order, over them Up and Down, Play and
// Remove. Each has the number of the click it plays on (dimmed when it goes
// with or after the one above, on that one's click), its object and its effect.
// Picked to edit on the Animations tab, dragged to reorder, played over the
// stage.
ColumnLayout {
    id: buildPane
    required property SlideEditState dialog
    objectName: "sideBuildPane"
    anchors.fill: parent
    spacing: 8
    readonly property SlideAnimationsSession animations: buildPane.dialog.edit ? buildPane.dialog.edit.animations : null
    readonly property var list: buildPane.dialog.animationList
    readonly property var drag: buildPane.dialog.buildDrag
    readonly property var picked: buildPane.dialog.currentAnimation
    readonly property bool playing: !!buildPane.animations && buildPane.animations.playing
    /// The picked one's place in the list; -1 for none.
    readonly property int pickedIndex: buildPane.list.findIndex(a => buildPane.isPicked(a))
    onPickedIndexChanged: {
        if (buildPane.pickedIndex >= 0)
            buildList.positionViewAtIndex(buildPane.pickedIndex, ListView.Contain)
    }

    function isPicked(entry) {
        return !!buildPane.picked && buildPane.picked.objectId === entry.objectId
               && buildPane.picked.order === entry.order
    }
    function movePicked(step) {
        buildPane.dialog.moveAnimation(buildPane.pickedIndex, buildPane.pickedIndex + step)
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        AppButton {
            objectName: "sideBuildUp"
            hint: qsTr("Move up")
            size: "control"
            iconSource: Icons.url("up", ink)
            enabled: Reorder.canStep(buildPane.pickedIndex, buildPane.list.length, -1)
            onClicked: buildPane.movePicked(-1)
        }
        AppButton {
            objectName: "sideBuildDown"
            hint: qsTr("Move down")
            size: "control"
            iconSource: Icons.url("down", ink)
            enabled: Reorder.canStep(buildPane.pickedIndex, buildPane.list.length, 1)
            onClicked: buildPane.movePicked(1)
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "sideBuildPlay"
            label: buildPane.playing ? qsTr("Stop") : qsTr("Play")
            size: "control"
            iconSource: Icons.url(buildPane.playing ? "stop" : "play", ink)
            enabled: buildPane.list.length > 0
            onClicked: buildPane.playing ? buildPane.animations.stop() : buildPane.animations.play()
        }
        AppButton {
            objectName: "sideBuildRemove"
            hint: qsTr("Remove")
            size: "control"
            iconSource: Icons.url("trash", ink)
            enabled: buildPane.pickedIndex >= 0
            onClicked: {
                buildPane.dialog.report(buildPane.animations.remove(buildPane.picked.objectId, buildPane.picked.order))
                buildPane.dialog.selectedAnimation = null
            }
        }
    }

    ListWell {
        Layout.fillWidth: true
        Layout.fillHeight: true

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            WellList {
                id: buildList
                objectName: "sideBuildList"
                emptyTitle: qsTr("Nothing builds on this slide")
                emptyHint: qsTr("Select an object, then pick an effect on the Animations tab.")
                interactive: !buildPane.drag.active
                // No current item: the view would keep its row and give it the keys.
                currentIndex: -1

                /// Show the builds as they are now, where the list was scrolled to: a
                /// view goes to its top for a new model. A drag ends, its row gone.
                function showBuilds() {
                    buildPane.drag.cancel()
                    const at = buildList.contentY
                    buildList.model = buildPane.list
                    buildList.currentIndex = -1
                    buildList.forceLayout()
                    const top = buildList.originY - buildList.topMargin
                    const bottom = buildList.originY + buildList.contentHeight + buildList.bottomMargin
                                 - buildList.height
                    buildList.contentY = Math.max(top, Math.min(at, bottom))
                }
                Component.onCompleted: buildList.showBuilds()
                Connections {
                    target: buildPane
                    function onListChanged() { buildList.showBuilds() }
                }

                delegate: PickRow {
                    id: buildRow
                    required property int index
                    required property var modelData
                    readonly property int step: buildRow.modelData.step
                    readonly property string effect: String(buildRow.modelData.label)
                    readonly property color cellInk: buildRow.selected ? Style.selectedInk(Style.textSoft)
                                                                       : Style.textSoft

                    /// The pointer at ``x``, ``y`` in the row, dragging it.
                    function follow(x, y) {
                        buildPane.drag.follow(buildRow.y + y, buildRow, x, y)
                    }

                    title: String(buildRow.modelData.name)
                    accessibleName: [buildRow.title, buildRow.effect,
                                     buildRow.step > 0 ? qsTr("click %1").arg(buildRow.step)
                                                       : qsTr("before the first click")].join(", ")
                    selected: buildPane.isPicked(buildRow.modelData)
                    draggable: true
                    lifted: buildPane.drag.active && buildPane.drag.from === buildRow.index
                    dropAbove: buildPane.drag.active && buildPane.drag.insertBefore === buildRow.index
                    dropBelow: buildPane.drag.active && buildRow.index === buildList.count - 1
                               && buildPane.drag.insertBefore === buildList.count
                    // The columns at the title's sides, each with its groove.
                    leading: Item {
                        width: Style.orderColumnW + 1 - buildRow.gap
                        height: buildRow.height
                        Text {
                            x: -buildRow.inset
                            width: Style.orderColumnW
                            anchors.verticalCenter: parent.verticalCenter
                            horizontalAlignment: Text.AlignHCenter
                            // Before the first click, with the slide.
                            text: buildRow.step > 0 ? qsTr("#%1").arg(buildRow.step) : "–"
                            color: buildRow.cellInk
                            opacity: buildRow.modelData.trigger === "on_click" ? 1 : Style.offOpacity
                            font.pixelSize: Style.fontBody
                        }
                        TableGroove {
                            x: Style.orderColumnW - buildRow.inset
                            height: parent.height
                        }
                    }
                    trailing: Item {
                        width: 90
                        height: buildRow.height
                        TableGroove { height: parent.height }
                        Text {
                            x: 1 + buildRow.inset
                            width: parent.width - x
                            anchors.verticalCenter: parent.verticalCenter
                            text: buildRow.effect
                            color: buildRow.cellInk
                            font.pixelSize: Style.fontBody
                            elide: Text.ElideRight
                        }
                    }
                    onClicked: buildPane.dialog.selectAnimation(buildRow.modelData)
                    onDragStarted: function (x, y) {
                        buildPane.drag.press(buildRow.index)
                        buildPane.drag.start("", "", 0, x, y)
                        buildRow.follow(x, y)
                    }
                    onDragMoved: function (x, y) { buildRow.follow(x, y) }
                    onDropped: buildPane.drag.finish()
                    onDragCanceled: buildPane.drag.cancel()
                }
            }
        }
    }
}
