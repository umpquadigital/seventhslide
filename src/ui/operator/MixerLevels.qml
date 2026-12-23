import QtQuick
import SeventhSlide

// A mixer channel's fader and, at its right, its meter, as long as the fader's
// travel: one scale reads both. A muted channel's go grey; the meter still
// reads, so the operator can see what Mute holds back.
Item {
    id: levels

    required property MixerChannel channel
    /// Between the fader and the meter.
    property int gap: 6
    /// The wheel steps the fader (VerticalFader.wheelSteps).
    property alias wheelSteps: fader.wheelSteps
    /// Where the travel starts, down from the top, and its length.
    readonly property alias inset: fader.inset
    readonly property alias travel: fader.travel

    /// How far below the top of the travel ``db`` is.
    function travelY(db) {
        return fader.travelY(levels.channel.mixer.faderPosition(db))
    }

    implicitWidth: meter.x + meter.width

    VerticalFader {
        id: fader
        height: parent.height
        position: levels.channel.faderPosition
        dimmed: levels.channel.muted
        onMoved: position => levels.channel.setGainDb(levels.channel.mixer.faderDb(position))
        onReset: levels.channel.setGainDb(0)
    }
    AudioMeterItem {
        id: meter
        x: fader.width + levels.gap
        y: fader.inset
        width: 9
        height: fader.travel
        mixer: levels.channel.mixer
        kind: levels.channel.kind
        channelId: levels.channel.channelId
        dimmed: levels.channel.muted
        trackColor: Style.meterTrack
        lowColor: Style.meterGreen
        midColor: Style.meterYellow
        highColor: Style.meterRed
        mutedColor: Style.meterMuted
    }
}
