pragma Singleton
import QtQml

// The modal surfaces on screen: each ModalScrim registers itself here while it
// is visible.
//
// Behind a modal the operator window's shortcuts stand down (``open``): the
// keys are the modal's, and must never drive the live output. Only ``dimmer``,
// the first scrim shown that has a tint, paints it, so the window dims once
// however many modals are stacked.
QtObject {
    readonly property bool open: shown.length > 0

    /// The window under the modals is worked live: the operator's, which says
    /// so as it is made.
    property bool overLive: false
    /// The keys drive the live output: no control takes one.
    readonly property bool keysLive: overLive && !open

    /// A sync holds the library, so nothing is saved to it for some seconds
    /// (``SessionFacade.libraryHeld``): a card that saves waits.
    property bool libraryHeld: false

    /// The visible scrims, the first shown first. Only ModalScrim changes it,
    /// through ``add`` and ``remove``.
    property var shown: []

    readonly property QtObject dimmer: {
        for (const scrim of shown) {
            if (scrim.tint.a > 0)
                return scrim
        }
        return null
    }

    /// The modal on top, which its scrim is in; null for none. Drawn on top:
    /// the highest, and of those as high as each other the last opened (a
    /// window can open under a message that is up).
    readonly property QtObject top: {
        let highest = shown[0]
        for (const scrim of shown) {
            if (scrim.parent?.z >= highest.parent?.z)
                highest = scrim
        }
        return highest?.parent ?? null
    }

    /// Whether Tab reaches ``item``: one in the modal on top or, with none
    /// open, in a window not worked live. (A menu is over the modal, not in
    /// it, and moves the keys among its rows itself.) A list's row is
    /// passed over, with all in it, while its ``rowKeys`` say ``passed``
    /// (WellList). One that has the keys stays a stop until they leave it: Qt
    /// will not take it out before.
    function tabReaches(item) {
        if (item.activeFocus)
            return true
        if (keysLive)
            return false
        let at = item
        while (at && at !== top) {
            if (at.rowKeys?.passed === true)
                return false
            at = at.parent
        }
        return at === top
    }

    function add(scrim) {
        if (shown.indexOf(scrim) < 0)
            shown = shown.concat([scrim])
    }

    function remove(scrim) {
        if (shown.indexOf(scrim) >= 0)
            shown = shown.filter(function (s) { return s !== scrim })
    }
}
