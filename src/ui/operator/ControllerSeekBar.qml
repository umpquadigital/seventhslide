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

    /// ``sec`` as the bar reads it: "1:05", and past an hour "1:15:03", as
    /// the web remote's clock does.
    function clock(sec) {
        const t = Math.max(0, Math.floor(sec))
        const two = n => String(n).padStart(2, "0")
        const h = Math.floor(t / 3600)
        const m = Math.floor((t % 3600) / 60)
        return (h > 0 ? h + ":" + two(m) : m) + ":" + two(t % 60)
    }

    Text {
        Layout.preferredWidth: Math.max(40, implicitWidth)
        horizontalAlignment: Text.AlignRight
        text: seekRow.clock(seekSlider.pressed ? seekSlider.value : seekRow.well.view.mediaPositionSec)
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
            const d = seekRow.well.view.mediaDurationSec
            return d > 0.05 ? d : 1
        }
        // The clock: it moves with every playback tick, a seek, and every change
        // of media state (LiveController forwards those as position changes too).
        shown: seekRow.well.view.mediaPositionSec
        trackHeight: 5
        knobSize: 16
        enabled: seekRow.well.view.mediaDurationSec > 0.05
        live: true

        /// Where the last seek of this drag went, so letting go where it
        /// already is seeks no more.
        property real sentSec: -1

        /// Seek to ``sec`` unless the last seek went there. True when it did.
        function seekTo(sec) {
            if (!seekSlider.enabled || sec === seekSlider.sentSec)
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
        text: seekRow.clock(seekRow.well.view.mediaDurationSec)
        color: Style.iconSoft
        font.pixelSize: Style.fontBody
        font.weight: Font.Medium
        font.features: { "tnum": 1 }
    }
}
