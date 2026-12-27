import QtQuick
import SeventhSlide

// The faint shadow round a window or a dialog's card stacked over another: the
// screen dims only once (Modals), so only this sets it off from the one below.
// Hidden for the window that dimmed the screen.
//
// Its window's scrim is the nearest shown one (Modals) that is an ancestor of
// the shadow or a child of one. A surface must keep its scrim there, or the
// shadow finds an outer window's, and hides while that one dims the screen.
SoftShadow {
    id: shadow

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
