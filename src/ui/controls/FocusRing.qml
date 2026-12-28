import QtQuick
import SeventhSlide
import "../js/InSight.js" as InSight
import "../js/ListKeys.js" as ListKeys

// The keyboard's part of a control, declared inside it: the outline while the
// control has the keys, and ``pressed`` on Space, Return or Enter. The control
// binds ``activeFocusOnTab`` to Modals.tabReaches and sets
// ``Keys.forwardTo: [ring]`` (AppButton). A click gives no control the focus,
// so the outline never shows for the pointer; Qt forwards keys only to a
// visible item, so they come only while it shows. As it shows, what scrolls
// round the control brings it into view.
//
// It presses as the key is let go, having seen it go down: a key held while a
// window closes or a menu opens presses nothing in what gets the keys next.
Rectangle {
    id: ring

    /// The outline's ink; a filled control gives one that stands out on it.
    property color ink: Style.focusEdge
    /// Only Space presses; Return goes on to the window (a list's row).
    property bool spaceOnly: false
    readonly property bool shown: !!ring.parent && ring.parent.activeFocus && ring.parent.visible
                                  && !Modals.keysLive
    signal pressed()

    /// The key that presses went down here.
    property bool _held: false

    function _presses(key) {
        return key === Qt.Key_Space
               || (!ring.spaceOnly && (key === Qt.Key_Return || key === Qt.Key_Enter))
    }

    anchors.fill: parent
    z: 1
    visible: ring.shown
    color: "transparent"
    radius: Style.radiusSmall
    border.width: 2
    border.color: ring.ink

    onShownChanged: {
        ring._held = false
        if (ring.shown)
            InSight.bring(ring.parent)
    }

    Keys.onPressed: function (event) {
        if (!ring._presses(event.key) || !ListKeys.plain(event))
            return
        event.accepted = true
        if (!event.isAutoRepeat)
            ring._held = true
    }
    Keys.onReleased: function (event) {
        if (!ring._held || event.isAutoRepeat || !ring._presses(event.key))
            return
        ring._held = false
        if (!ListKeys.plain(event))
            return
        event.accepted = true
        ring.pressed()
    }
}
