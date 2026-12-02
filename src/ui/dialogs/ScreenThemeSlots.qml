pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// One output's themes in a theme map: its icon and name, then its slots, a row per
// category with two side by side (the song editor's theme changes and a
// service's settings). A map with slots in more than one category heads each
// row with it. ``beside`` (a service's audio fades) takes the place of the
// last row's second slot, which a row of one slot leaves empty, from its
// heading down.
Rectangle {
    id: block
    required property ThemeMapEditor map
    required property string outputId
    required property string outputName
    /// The output's glyph (Output window > General).
    required property string outputIcon
    /// What sits beside the last row's one slot; none for nothing.
    property Item beside: null
    readonly property bool headed: block.map.slotGroups.length > 1
    /// The width of one slot, two to a row.
    readonly property real slotW: (column.width - 10) / 2

    height: column.implicitHeight + 24
    radius: Style.radiusLarge
    color: Style.groupBg
    border.color: Style.groupEdge

    Column {
        id: column
        x: 12
        y: 12
        width: parent.width - 24
        spacing: 10

        // Its icon, tiled as the Outputs settings show it, and its name.
        Row {
            width: parent.width
            spacing: 8
            HandleTile {
                id: iconTile
                width: 22
                height: 22
                iconSource: Icons.url(block.outputIcon, Style.textSoft, 2)
            }
            Text {
                width: parent.width - iconTile.width - parent.spacing
                anchors.verticalCenter: iconTile.verticalCenter
                text: block.outputName
                color: Style.textBright
                font.pixelSize: Style.fontBody
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }
        Repeater {
            model: block.map.slotGroups
            delegate: Row {
                id: group
                required property var modelData
                required property int index
                /// Whether ``beside`` sits in this row.
                readonly property bool holds: block.beside !== null
                                              && group.index === block.map.slotGroups.length - 1
                                              && group.modelData.slots.length === 1
                width: column.width
                spacing: 10

                Column {
                    width: group.holds ? block.slotW : parent.width
                    spacing: 4

                    Text {
                        visible: block.headed
                        width: parent.width
                        text: String(group.modelData.label || "")
                        color: Style.textCaption
                        font.pixelSize: Style.fontSmall
                        elide: Text.ElideRight
                    }
                    Row {
                        spacing: 10
                        Repeater {
                            model: group.modelData.slots
                            delegate: ThemeSlot {
                                id: tile
                                required property var modelData
                                width: block.slotW
                                map: block.map
                                pick: tile.modelData
                                outputId: block.outputId
                                outputName: block.outputName
                            }
                        }
                    }
                }
                Item {
                    id: holder
                    visible: group.holds
                    width: block.slotW
                    height: group.holds ? block.beside.implicitHeight : 0

                    // ``beside`` is the block's: it is shown here.
                    function take() {
                        if (group.holds) {
                            block.beside.parent = holder
                            block.beside.width = Qt.binding(function () { return holder.width })
                        }
                    }
                    Component.onCompleted: holder.take()
                    Connections {
                        target: group
                        function onHoldsChanged() { holder.take() }
                    }
                    Connections {
                        target: block
                        function onBesideChanged() { holder.take() }
                    }
                }
            }
        }
    }
}
