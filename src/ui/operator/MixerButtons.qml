import QtQuick
import SeventhSlide

// A mixer channel's Mute and Listen: side by side, or one over the other with
// ``columns`` 1.
Grid {
    id: buttons

    required property MixerChannel channel

    columns: 2
    spacing: 4

    IconToolButton {
        hint: buttons.channel.muted ? qsTr("Unmute") : qsTr("Mute")
        size: "compact"
        icon: buttons.channel.muted ? "speakerMuted" : "audio"
        danger: buttons.channel.muted
        onClicked: buttons.channel.toggleMuted()
    }
    IconToolButton {
        hint: qsTr("Listen")
        size: "compact"
        icon: "headphones"
        toggled: buttons.channel.listen
        toggledKind: "on"
        onClicked: buttons.channel.toggleListen()
    }
}
