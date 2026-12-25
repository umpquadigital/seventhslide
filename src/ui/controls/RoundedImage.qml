pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import SeventhSlide

// An image cut to rounded top corners, so a picture filling a rounded card's
// top keeps the card's corners rather than poking square past them (the theme
// picker's cards, the song editor's theme changes). The cut is a shader's,
// which the software renderer cannot run: there the image keeps its square
// corners rather than not being drawn at all.
Image {
    id: image

    layer.enabled: image.GraphicsInfo.api !== GraphicsInfo.Software
    layer.effect: MultiEffect {
        maskEnabled: true
        maskSource: shape
        // A soft edge a pixel wide: the corners antialiased.
        maskThresholdMin: 0.5
        maskSpreadAtMin: 1.0
    }

    // The shape kept, drawn only as the mask.
    Rectangle {
        id: shape
        anchors.fill: parent
        visible: false
        layer.enabled: true
        layer.smooth: true
        antialiasing: true
        color: "black"
        topLeftRadius: Style.radiusLarge
        topRightRadius: Style.radiusLarge
    }
}
