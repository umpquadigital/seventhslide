import QtQuick
import SeventhSlide

// A ribbon button: the app's control-height button, an icon with or without
// a label, in the app's one tint when toggled.
AppButton {
    size: "ribbon"
    strokeWidth: 2
    toggledKind: "on"
    // Out of any field first, so what it holds lands on what it was typed for.
    takesFocus: true
}
