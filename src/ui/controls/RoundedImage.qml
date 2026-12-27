pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import SeventhSlide

// An image cut to rounded top corners, for a picture that fills a rounded
// card's top. The cut is a shader's, which the software renderer cannot run:
// there the image keeps its square corners.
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
