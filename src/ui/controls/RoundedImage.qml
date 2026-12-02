pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import SeventhSlide

// An image cut to rounded corners, so a picture filling a rounded card's top
// keeps the card's corners rather than poking square past them (the theme
// picker's cards, the song editor's theme changes). Each corner takes its own
// radius, ``radius`` when not set; with none the image is drawn as is. The
// cut is a shader's, which the software renderer cannot run: there the image
// keeps its square corners rather than not being drawn at all.
Image {
    id: image
    /// The radius of each corner not given one of its own.
    property real radius: 0
    property real topLeftRadius: image.radius
    property real topRightRadius: image.radius
    property real bottomLeftRadius: image.radius
    property real bottomRightRadius: image.radius
    readonly property bool rounded: image.topLeftRadius > 0 || image.topRightRadius > 0
                                    || image.bottomLeftRadius > 0 || image.bottomRightRadius > 0

    layer.enabled: image.rounded && image.GraphicsInfo.api !== GraphicsInfo.Software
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
        topLeftRadius: image.topLeftRadius
        topRightRadius: image.topRightRadius
        bottomLeftRadius: image.bottomLeftRadius
        bottomRightRadius: image.bottomRightRadius
    }
}
