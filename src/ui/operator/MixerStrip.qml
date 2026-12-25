pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One channel strip of the Audio Mixer, as OBS's vertical mixer draws one:
// the stack's or output's glyph and name on a band, its level in dB, the
// fader and the meter with the scale of decibels beside them, and Mute and
// Listen. The scale reads both: the meter's bars are dBFS, and the fader is
// what it takes off the sound, each on the fader's taper.
MixerChannel {
    id: strip

    implicitWidth: 70

    // The hairline between strips.
    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: Style.wellEdge
    }

    // The name, on a band the colour of the panels' toolbars.
    Rectangle {
        id: heading
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.rightMargin: 1
        height: 24
        color: Style.panelBg

        Row {
            anchors.centerIn: parent
            spacing: 4
            Image {
                id: glyph
                anchors.verticalCenter: parent.verticalCenter
                width: 12
                height: 12
                visible: strip.icon.length > 0
                source: strip.icon.length ? Icons.url(strip.icon, Style.cardLabel, 2) : ""
                sourceSize: Qt.size(12, 12)
            }
            Text {
                id: title
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, heading.width - 10
                                - (glyph.visible ? glyph.width + parent.spacing : 0))
                text: strip.name
                textFormat: Text.PlainText
                color: Style.cardLabel
                font.pixelSize: Style.fontSmall
                font.bold: true
                elide: Text.ElideRight
            }
        }
        HoverHandler {
            id: headingHover
        }
        // A name too long for the strip, whole.
        HintTip {
            text: strip.name
            shown: headingHover.hovered && title.truncated
        }
    }
    Rectangle {
        id: headingRule
        anchors.top: heading.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.rightMargin: 1
        height: 1
        color: Style.cardHairline
    }

    ColumnLayout {
        anchors.top: headingRule.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        // The hairline's pixel is not the strip's.
        anchors.rightMargin: 1
        anchors.topMargin: 6
        anchors.bottomMargin: 8
        spacing: 4

        Text {
            Layout.fillWidth: true
            text: strip.gainText
            color: strip.muted ? Style.textFaint : Style.textMuted
            font.pixelSize: Style.fontCaption
            font.features: { "tnum": 1 }
            horizontalAlignment: Text.AlignHCenter
        }

        // Fader, meter and scale, side by side.
        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: scale.x + scale.width
            Layout.fillHeight: true
            Layout.minimumHeight: 60

            MixerLevels {
                id: levels
                height: parent.height
                channel: strip
            }

            Item {
                id: scale
                anchors.left: levels.right
                anchors.leftMargin: 4
                y: levels.inset
                width: childrenRect.width
                height: levels.travel
                Repeater {
                    model: strip.marks
                    delegate: Text {
                        required property real modelData
                        // From the left, so that the minus signs line up.
                        y: Math.round(levels.travelY(modelData) + (1 - height) / 2)
                        // On a short strip -5 would run into -10: it is left out.
                        visible: modelData !== -5
                                 || levels.travelY(-10) - levels.travelY(-5) >= height
                        text: strip.markText(modelData)
                        color: Style.meterTick
                        font.pixelSize: Style.fontMicro
                    }
                }
            }
        }

        MixerButtons {
            Layout.alignment: Qt.AlignHCenter
            channel: strip
        }
    }
}
