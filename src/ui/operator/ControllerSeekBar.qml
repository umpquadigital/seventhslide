pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The controller's seek bar for live video and audio: the position, a slider
// and the length.
RowLayout {
    id: seekRow
    /// Untyped, since ControllerWell makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var well // ControllerWell
    spacing: 10
    Layout.fillWidth: true
    Layout.preferredHeight: 38
    visible: seekRow.well.mediaControls

    Text {
        Layout.preferredWidth: Math.max(40, implicitWidth)
        horizontalAlignment: Text.AlignRight
        text: seekRow.well.formatMediaClock(
                  seekSlider.pressed ? seekSlider.value
                  : (seekRow.well.ready ? seekRow.well.view.mediaPositionSec : 0))
        color: Style.iconSoft
        font.pixelSize: Style.fontBody
        font.weight: Font.Medium
        font.features: { "tnum": 1 }
    }

    AppSlider {
        id: seekSlider
        Layout.fillWidth: true
        Layout.preferredHeight: 38
        from: 0
        to: {
            const d = seekRow.well.ready ? seekRow.well.view.mediaDurationSec : 0
            return d > 0.05 ? d : 1
        }
        // The clock: it moves with every playback tick, a seek, and every change
        // of media state (LiveController forwards those as position changes too).
        shown: seekRow.well.ready ? seekRow.well.view.mediaPositionSec : 0
        trackHeight: 5
        knobSize: 16
        enabled: !!(seekRow.well.ready && seekRow.well.view.mediaDurationSec > 0.05)
        live: true

        /// Where the last seek of this drag went, so letting go where it
        /// already is seeks no more.
        property real sentSec: -1

        /// Seek to ``sec`` unless the last seek went there. True when it did.
        function seekTo(sec) {
            if (!seekRow.well.ready || !seekSlider.enabled || sec === seekSlider.sentSec)
                return false
            seekSlider.sentSec = sec
            seekRow.well.view.mediaSeek(sec)
            return true
        }

        // A drag seeks at once, then at most every scrubGap.interval: each
        // seek empties what the player decoded ahead, so one per mouse move
        // only stutters.
        Timer {
            id: scrubGap
            interval: 100
            onTriggered: {
                if (seekSlider.seekTo(seekSlider.value))
                    scrubGap.restart()
            }
        }

        onMoved: {
            seekRow.well.interacted()
            if (!scrubGap.running && seekTo(value))
                scrubGap.start()
        }
        onPressedChanged: {
            if (pressed) {
                seekRow.well.interacted()
                seekSlider.sentSec = value
            } else {
                scrubGap.stop()
                seekTo(value)
            }
        }
    }

    Text {
        Layout.preferredWidth: Math.max(40, implicitWidth)
        horizontalAlignment: Text.AlignLeft
        text: seekRow.well.formatMediaClock(seekRow.well.ready ? seekRow.well.view.mediaDurationSec : 0)
        color: Style.iconSoft
        font.pixelSize: Style.fontBody
        font.weight: Font.Medium
        font.features: { "tnum": 1 }
    }
}
