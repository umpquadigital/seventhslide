import QtQuick
import SeventhSlide

// One channel of the Audio Mixer, a stack's or an output's: its values, the
// changes it asks the mixer for, and its scale's marks. MixerStrip draws it
// vertically, MixerRow horizontally.
Item {
    id: channel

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

    /// The scale's marks, in decibels.
    readonly property var marks: [0, -5, -10, -20, -40, -Infinity]

    function markText(db) {
        return db === 0 ? "0" : (db === -Infinity ? "\u2212\u221e" : "\u2212" + -db)
    }

    function setGainDb(db) {
        channel._report(channel.mixer.setGainDb(channel.kind, channel.channelId, db))
    }
    function toggleMuted() {
        channel._report(channel.mixer.setMuted(channel.kind, channel.channelId, !channel.muted))
    }
    function toggleListen() {
        channel._report(channel.mixer.setListen(channel.kind, channel.channelId, !channel.listen))
    }
    function _report(error) {
        if (error.length)
            channel.failed(error)
    }
}
