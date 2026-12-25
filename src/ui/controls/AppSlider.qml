import QtQuick
import QtQuick.Controls
import SeventhSlide

// A slider, its track filled with the accent up to the knob. It stands at
// ``shown``, except while the hand holds the knob.
Slider {
    id: control
    required property real shown
    property real trackHeight: 4
    property real knobSize: 12

    // Delayed, so a range that changes with ``shown`` is there first and the
    // value is not clamped to the old one. Let go of, the value stays where
    // the hand left it rather than going back to before.
    Binding on value {
        value: control.shown
        when: !control.pressed
        delayed: true
        restoreMode: Binding.RestoreNone
    }

    background: Rectangle {
        x: control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        implicitWidth: 200
        implicitHeight: control.trackHeight
        width: control.availableWidth
        height: implicitHeight
        radius: height / 2
        color: Style.sliderTrack
        border.color: Style.sliderTrackEdge

        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: parent.radius
            color: Style.accent
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + (control.availableHeight - height) / 2
        implicitWidth: control.knobSize
        implicitHeight: control.knobSize
        radius: height / 2
        color: control.pressed ? Style.sliderKnobPressed
               : (control.hovered ? Style.sliderKnobHover : Style.sliderKnob)
        border.color: Style.sliderKnobEdge
    }
}
