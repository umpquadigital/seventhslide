import QtQuick
import SeventhSlide

// A ribbon button: the app's control-height button, an icon with or without
// a label.
AppButton {
    size: "ribbon"
    strokeWidth: 2
    // Out of any field first, so what it holds lands on what it was typed for.
    takesFocus: true
}
