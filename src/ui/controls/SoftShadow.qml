pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The soft shadow round a surface that floats over others: a menu, or a
// window or dialog stacked over another (ModalShadow). Declare it in the
// surface, whose corners are Style.radiusLarge; where the surface clips,
// beside it, with ``anchors.fill`` given. It reaches past those bounds and
// takes no input.
//
// It is rounded rings, each farther out and fainter, since the software
// renderer draws no effects. Style.shadowDrop lowers them, so they start that
// far inside the surface: a gap would show along its foot otherwise.
Item {
    id: shadow
    anchors.fill: parent
    z: -1

    /// The ring's width. Each ring is one shade, so this is the size of a step
    /// in the fade; at this size no step is seen.
    readonly property int step: 2

    /// The rings inside the surface's edge, and all of them.
    readonly property int _inside: Math.ceil(Style.shadowDrop / shadow.step)
    readonly property int _rings: shadow._inside + Math.ceil(3 * Style.shadowSoftness / shadow.step)

    Repeater {
        // ``visible`` is false while what it is in is hidden too, so a closed
        // menu holds no rings.
        model: shadow.visible ? shadow._rings : 0

        delegate: Rectangle {
            required property int index
            /// The ring's inner and outer edges, out from the surface's edge.
            readonly property real inner: (index - shadow._inside) * shadow.step
            readonly property real outer: inner + shadow.step

            x: -outer
            y: Style.shadowDrop - outer
            width: shadow.width + 2 * outer
            height: shadow.height + 2 * outer
            // Its inner edge has the next ring in's outer corner.
            radius: Math.max(0, Style.radiusLarge + outer)
            color: "transparent"
            border.color: Style.shadow
            border.width: shadow.step
            // The outer half of a blurred edge's falloff (the logistic curve
            // that is close to the normal one), taken at the ring's middle; no
            // darker inside the edge.
            opacity: Style.shadowStrength * 2
                     / (1 + Math.exp(1.702 * Math.max(0, inner + shadow.step / 2) / Style.shadowSoftness))
        }
    }
}
