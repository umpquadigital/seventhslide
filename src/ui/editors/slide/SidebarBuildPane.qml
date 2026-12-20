pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// Build: the slide's animations in order, each step's number on
// the one that starts it; picked to edit on the Animations tab, dragged
// to reorder, played over the stage
SidebarSlidePane {
    id: buildPane
    required property SlideEditState dialog
    objectName: "sideBuildPane"
    anchors.fill: parent
    slideIndex: buildPane.dialog.edit ? buildPane.dialog.edit.slides.index : -1
    readonly property var list: buildPane.dialog.animationList || []
    readonly property var drag: buildPane.dialog.buildDrag
    tools: [
        AppButton {
            objectName: "sideBuildPlay"
            hint: buildPane.dialog.edit && buildPane.dialog.edit.animations.playing ? qsTr("Stop") : qsTr("Play")
            size: "compact"
            ghost: true
            enabled: buildPane.list.length > 0
            iconSource: Icons.url(buildPane.dialog.edit && buildPane.dialog.edit.animations.playing ? "stop" : "play",
                                  Style.text)
            onClicked: buildPane.dialog.edit.animations.playing ? buildPane.dialog.edit.animations.stop()
                                                                : buildPane.dialog.edit.animations.play()
        }
    ]

    Flickable {
        id: buildFlick
        anchors.fill: parent
        contentHeight: buildList.implicitHeight
        clip: true
        interactive: !buildPane.drag.active
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}
        GroupList {
            id: buildList
            objectName: "sideBuildList"
            width: buildFlick.width - Style.scrollGutter(buildFlick)
            visible: buildPane.list.length > 0
            Repeater {
                model: buildPane.list
                delegate: GroupRow {
                    id: buildRow
                    required property int index
                    required property var modelData
                    readonly property var picked: buildPane.dialog.currentAnimation
                    selected: !!buildRow.picked && buildRow.picked.objectId === buildRow.modelData.objectId
                              && buildRow.picked.order === buildRow.modelData.order
                    interactive: true
                    accessibleName: String(buildRow.modelData.name) + ", " + String(buildRow.modelData.summary)
                    lifted: buildPane.drag.active && buildPane.drag.from === buildRow.index
                    dropAbove: buildPane.drag.active && buildPane.drag.insertBefore === buildRow.index
                    dropBelow: buildPane.drag.active && buildRow.index === buildPane.list.length - 1
                               && buildPane.drag.insertBefore === buildPane.list.length
                    onClicked: buildPane.dialog.selectAnimation(buildRow.modelData)
                    HandleTile {
                        // The step a click starts; none for one that
                        // goes with or after another.
                        text: buildRow.modelData.step > 0 ? String(buildRow.modelData.step) : ""
                        draggable: true
                        ReorderMouseArea {
                            anchors.fill: parent
                            reorder: buildPane.drag
                            rows: buildList.column
                            index: buildRow.index
                            label: String(buildRow.modelData.name)
                        }
                    }
                    Column {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            width: parent.width
                            text: String(buildRow.modelData.name)
                            color: Style.textBright
                            font.pixelSize: Style.fontBody
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width
                            text: String(buildRow.modelData.summary)
                            color: Style.textSoft
                            font.pixelSize: Style.fontSmall
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
        EmptyListNote {
            width: buildFlick.width - 24
            x: 12
            visible: buildPane.list.length === 0
            title: qsTr("Nothing builds on this slide")
            hint: qsTr("Select an object, then pick an effect on the Animations tab.")
        }
    }
}
