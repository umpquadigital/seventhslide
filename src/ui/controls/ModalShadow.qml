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
SoftShadow {
    id: shadow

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
}
