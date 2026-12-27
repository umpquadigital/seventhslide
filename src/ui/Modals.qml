pragma Singleton
import QtQml

// The modal surfaces on screen. Every dialog, sheet and editor takes input
// through a ModalScrim, and each scrim registers itself here while it is
// visible, so nothing has to keep a list of dialogs.
//
// The operator window's shortcuts use ``open``: behind a modal, keys belong to
// the modal (an arrow nudges the selected object) and must never drive the
// live output.
//
// The window dims once, however many modals are stacked: only ``dimmer``
// paints its tint, and every other scrim still takes input but draws nothing.
// The dimmer is the first scrim shown that has a tint, so a confirm or picker
// opened over a sheet leaves the window behind exactly as dark as it was.
QtObject {
    readonly property bool open: shown.length > 0

    /// The window under the modals is worked live: the operator's, which says
    /// so as it is made.
    property bool overLive: false
    /// The keys drive the live output: no control takes one.
    readonly property bool keysLive: overLive && !open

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
