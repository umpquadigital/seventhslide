pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// One output's themes in a theme map, a row per category. ``beside`` (a
// service's audio fades) fills the last row, where that has one slot.
Rectangle {
    id: block
    required property ThemeMapEditor map
    required property string outputId
    required property string outputName
    /// The output's glyph (Output window > General).
    required property string outputIcon
    /// What sits beside the last row's one slot; none for nothing.
    property Component beside: null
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
                textFormat: Text.PlainText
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
                        text: group.modelData.label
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
                Loader {
                    active: group.holds
                    visible: group.holds
                    width: block.slotW
                    sourceComponent: block.beside
                }
            }
        }
    }
}
