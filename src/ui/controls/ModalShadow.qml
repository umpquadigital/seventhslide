pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The faint shadow round a window or a dialog's card that is stacked over
// another. The window behind dims only once (ModalScrim), and windows share
// one face, so a window opened over another is told from it by this shadow
// falling across the one below. The window that dimmed the screen needs none:
// the dim sets it apart, so its shadow stays hidden.
//
// Give it the surface's size and corners: as the surface's child, under it
// (``anchors.fill: parent; z: -1``), or, where the surface clips its
// children, as a sibling declared just before it (``anchors.fill: box``). It
// reaches past those bounds and takes no input.
//
// Its window's scrim is found, not given: the nearest shown scrim (Modals)
// that is an ancestor of the shadow (a dialog's card is its scrim's child) or
// a child of one (a window's shell sits beside its scrim). A surface must keep
// its scrim in one of those places. One whose scrim was anywhere else would
// find an outer window's instead, and so lose its shadow while that window
// dims the screen.
//
// It is drawn without effects, which the software renderer could not draw:
// rounded rings around the surface, each a step farther out and fainter, so
// together they fall off as a blurred edge would. It is the same on every
// side: darkest at the edge, gone three times Style.shadowSoftness out. (Two
// would do over the dark faces of the windows, but not over the bright text
// on them.) The rings are made only while the shadow shows, so a dialog that
// is not open, or is the one that dims the screen, holds none.
Item {
    id: shadow

    /// The surface's corner radius.
    property real radius: 0

    /// The ring's width. Each ring is one shade, so this is the size of a step
    /// in the fade; at this size no step is seen.
    readonly property int step: 2

    readonly property int _rings: Math.ceil(3 * Style.shadowSoftness / shadow.step)

    /// The scrim of the window this shadow is under: the nearest shown one
    /// (see above). While that window is hidden it may be an outer window's,
    /// or null; the shadow is hidden with it then.
    readonly property Item _scrim: {
        const shown = Modals.shown
        for (let item = shadow.parent; item; item = item.parent) {
            if (shown.indexOf(item) >= 0)
                return item
            for (const child of item.children) {
                if (shown.indexOf(child) >= 0)
                    return child
            }
        }
        return null
    }

    visible: Modals.dimmer !== shadow._scrim

    Repeater {
        // ``visible`` is false while the window is hidden too.
        model: shadow.visible ? shadow._rings : 0

        delegate: Rectangle {
            required property int index
            /// The ring's inner and outer edges, out from the surface's edge.
            readonly property real inner: index * shadow.step
            readonly property real outer: inner + shadow.step

            x: -outer
            y: -outer
            width: shadow.width + 2 * outer
            height: shadow.height + 2 * outer
            // Its inner edge has the next ring in's outer corner.
            radius: shadow.radius + outer
            color: "transparent"
            border.color: Style.shadow
            border.width: shadow.step
            // The outer half of a blurred edge's falloff (the logistic curve
            // that is close to the normal one), taken at the ring's middle:
            // full strength at the edge.
            opacity: Style.shadowStrength * 2
                     / (1 + Math.exp(1.702 * (inner + shadow.step / 2) / Style.shadowSoftness))
        }
    }
}
