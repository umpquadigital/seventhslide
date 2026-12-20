pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One channel strip of the Audio Mixer, as OBS's vertical mixer draws one:
// the stack's or output's glyph and name on a band, its level in dB, the
// fader and the meter with the scale of decibels beside them, and Mute and
// Listen. The scale reads both: the meter's bars are dBFS, and the fader is
// what it takes off the sound, each on the fader's taper. A muted strip's
// meter and fader go grey; the meter still reads, so the operator can see
// what Mute holds back.
Item {
    id: strip

    required property MixerController mixer
    /// "stack" or "output".
    required property string kind
    required property string channelId
    required property string name
    required property string icon
    required property string gainText
    required property real faderPosition
    required property bool muted
    required property bool listen
    /// A change the mixer refused, for the panel to show.
    signal failed(string message)

    implicitWidth: 70

    function report(error) {
        if (error.length)
            strip.failed(error)
    }

    // The hairline between strips.
    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: Style.wellEdge
    }

    // The name, on a band like the Outputs panel's cards have.
    Rectangle {
        id: heading
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.rightMargin: 1
        height: 24
        color: Style.cardTopbar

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

            VerticalFader {
                id: fader
                height: parent.height
                position: strip.faderPosition
                dimmed: strip.muted
                onMoved: position => strip.report(
                             strip.mixer.setGainDb(strip.kind, strip.channelId,
                                                   strip.mixer.faderDb(position)))
                onReset: strip.report(strip.mixer.setGainDb(strip.kind, strip.channelId, 0))
            }

            AudioMeterItem {
                id: meter
                anchors.left: fader.right
                anchors.leftMargin: 6
                y: fader.inset
                width: 9
                height: fader.travel
                mixer: strip.mixer
                kind: strip.kind
                channelId: strip.channelId
                dimmed: strip.muted
                trackColor: Style.meterTrack
                lowColor: Style.meterGreen
                midColor: Style.meterYellow
                highColor: Style.meterRed
                mutedColor: Style.meterMuted
            }

            Item {
                id: scale
                anchors.left: meter.right
                anchors.leftMargin: 4
                y: fader.inset
                width: childrenRect.width
                height: fader.travel
                Repeater {
                    model: [0, -5, -10, -20, -40, -Infinity]
                    delegate: Text {
                        required property real modelData
                        // From the left, so that the minus signs line up.
                        y: Math.round(fader.travelY(strip.mixer.faderPosition(modelData))
                                      + (1 - height) / 2)
                        // On a short strip -5 would run into -10: it is left out.
                        visible: modelData !== -5
                                 || fader.travelY(strip.mixer.faderPosition(-10))
                                    - fader.travelY(strip.mixer.faderPosition(-5)) >= height
                        text: modelData === 0 ? "0"
                            : (modelData === -Infinity ? "\u2212\u221e" : "\u2212" + -modelData)
                        color: Style.meterTick
                        font.pixelSize: Style.fontMicro
                    }
                }
            }
        }

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 4
            IconToolButton {
                hint: strip.muted ? qsTr("Unmute") : qsTr("Mute")
                size: "compact"
                icon: strip.muted ? "speakerMuted" : "audio"
                danger: strip.muted
                onClicked: strip.report(strip.mixer.setMuted(strip.kind, strip.channelId,
                                                             !strip.muted))
            }
            IconToolButton {
                hint: qsTr("Listen")
                size: "compact"
                icon: "headphones"
                toggled: strip.listen
                toggledKind: "on"
                onClicked: strip.report(strip.mixer.setListen(strip.kind, strip.channelId,
                                                              !strip.listen))
            }
        }
    }
}
