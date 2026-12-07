import QtQuick
import SeventhSlide

// A length of time kept in milliseconds and typed in seconds: a transition's
// or an animation's, on the ribbon by default. ``label`` says which; the
// limits and the step suit a transition, and a caller sets others where its
// time differs (an animation's delay, the take's fade).
//
//   DurationField { value: ms; onCommit: function (n) { setMs(n) } }
NumberField {
    label: qsTr("Duration")
    unit: qsTr("s")
    displayScale: 0.001
    decimals: 2
    fieldWidth: 84
    step: 50
    minValue: 0
    maxValue: 10000
}
