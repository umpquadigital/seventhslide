pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A channel of the horizontal Audio Mixer: its name and level on a line, and
// under it Mute over Listen, then the fader and the meter, which run left to
// right with the scale of decibels below them.
MixerChannel {
    id: row

    implicitHeight: buttons.y + buttons.height + 9

    // The hairline between rows.
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Style.wellEdge
    }

    // The name and the level, over the buttons and the fader.
    Item {
        id: heading
        x: 10
        y: 7
        width: row.width - 2 * x
        height: 16

        Image {
            id: glyph
            visible: row.icon.length > 0
            anchors.verticalCenter: title.verticalCenter
            width: 12
            height: 12
            source: row.icon.length ? Icons.url(row.icon, Style.cardLabel, 2) : ""
            sourceSize: Qt.size(12, 12)
        }
        Text {
            id: title
            x: glyph.visible ? glyph.width + 5 : 0
            width: level.x - 8 - x
            text: row.name
            textFormat: Text.PlainText
            color: Style.cardLabel
            font.pixelSize: Style.fontSmall
            font.bold: true
            elide: Text.ElideRight
        }
        Text {
            id: level
            anchors.right: parent.right
            anchors.baseline: title.baseline
            text: row.gainText
            color: row.muted ? Style.textFaint : Style.textMuted
            font.pixelSize: Style.fontCaption
            font.features: { "tnum": 1 }
        }
        HoverHandler {
            id: headingHover
        }
        // A name too long for the row, whole.
        HintTip {
            text: row.name
            shown: headingHover.hovered && title.truncated
        }
    }

    MixerButtons {
        id: buttons
        x: heading.x
        y: heading.y + heading.height + 5
        channel: row
        columns: 1
    }

    Item {
        id: lanes
        // The groove as far from the buttons as they are from the row's edge.
        x: buttons.x + buttons.width + heading.x - levels.inset
        y: buttons.y + Math.round((buttons.height - height) / 2)
        width: Math.max(60, heading.x + heading.width - x)
        height: ticks.y + ticks.height

        // Turned a quarter clockwise about its top left corner and moved back:
        // its top is at the right, and the meter under the fader.
        MixerLevels {
            id: levels
            x: lanes.width
            height: lanes.width
            rotation: 90
            transformOrigin: Item.TopLeft
            channel: row
            gap: 3
            // The faders fill the rows of a list that scrolls down: a wheel
            // rolled to scroll it must not move a level on the way.
            wheelSteps: false
        }

        Item {
            id: ticks
            y: levels.width + 2
            width: lanes.width
            height: 11
            Repeater {
                model: row.marks
                delegate: Text {
                    required property real modelData
                    // Under its mark, the ends kept from the groove's start to
                    // the lane's end.
                    x: Math.max(levels.inset,
                                Math.min(lanes.width - width,
                                         Math.round(lanes.width - levels.inset
                                                    - levels.travelY(modelData) - (1 + width) / 2)))
                    // As the row gets shorter -5 is left out, then -40 and -10.
                    visible: {
                        const fits = (low, high) =>
                            levels.travelY(low) - levels.travelY(high) >= width + 4
                        if (modelData === -5)
                            return fits(-10, -5)
                        return (modelData !== -40 && modelData !== -10) || fits(-40, -20)
                    }
                    text: row.markText(modelData)
                    color: Style.meterTick
                    font.pixelSize: Style.fontMicro
                }
            }
        }
    }
}
