import QtQuick
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// A library list row under the pointer: a press selects by the tab's
// ``selection`` rules, a drag past the tab's threshold carries the selection
// away, a drag that began as a marquee widens it, and a double-click is
// ``activated``. Where a drag goes is the tab's: by default to the service
// column or a stack's tab (``dragStarted``: the tab begins it with what it
// carries; Shift held at a tab's drop sends it live), and a media tab's own
// moves in its folders (MediaBrowserEntryArea). The press state is the
// tab's (``pressX``, ``libDragging``), so one drag runs at a time.
MouseArea {
    id: press
    required property LibraryTab libraryTab
    required property ListSelection selection
    /// The row's key in ``selection``; null for a row it does not hold (a
    /// press then leaves the selection alone).
    required property var key
    /// A drag may start (Bibles: only while it has somewhere to go).
    property bool canDrag: true
    /// A double-click selects the row alone before it is ``activated``.
    property bool activatesAlone: true
    /// What takes the keyboard after a press; null for nothing.
    property Item focusTarget: null
    /// The press selected: how ``selection`` took it ("select", "keep",
    /// "toggle", "range"), or "none" for a row with no key.
    signal rowPressed(string mode)
    /// The drag begins at ``x``, ``y`` here.
    signal dragStarted(real x, real y)
    signal activated(bool live)

    anchors.fill: parent
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    preventStealing: true

    onPressed: function (mouse) {
        const tab = press.libraryTab
        tab.interacted()
        tab.libDragging = false
        tab.pressX = mouse.x
        tab.pressY = mouse.y
        tab.pressMs = Date.now()
        press.rowPressed(press.key === null ? "none"
                                            : press.selection.press(press.key, mouse.modifiers))
        if (press.focusTarget)
            press.focusTarget.forceActiveFocus()
    }
    onPositionChanged: function (mouse) {
        if (!press.pressed)
            return
        if (press.selection.marqueeActive) {
            press.selection.updateMarquee(press, mouse.x, mouse.y)
            return
        }
        const tab = press.libraryTab
        if (tab.libDragging) {
            tab.rowDragMoved(press, mouse.x, mouse.y)
            return
        }
        if (!MultiSelect.shouldStartDrag(mouse.x - tab.pressX, mouse.y - tab.pressY,
                                         tab.dragThreshold, Date.now() - tab.pressMs))
            return
        if (!press.canDrag)
            return
        press.selection.keepOnRelease()
        tab.libDragging = true
        press.dragStarted(mouse.x, mouse.y)
        tab.rowDragMoved(press, mouse.x, mouse.y)
    }
    onReleased: function (mouse) {
        if (press.selection.marqueeActive) {
            press.selection.updateMarquee(press, mouse.x, mouse.y)
            press.selection.endMarquee()
        } else {
            if (!press.libraryTab.libDragging)
                press.selection.release()
            press.libraryTab.rowReleased(press, mouse.x, mouse.y,
                                         !!(mouse.modifiers & Qt.ShiftModifier))
        }
        press.libraryTab.libDragging = false
    }
    onCanceled: {
        if (press.selection.marqueeActive)
            press.selection.endMarquee()
        press.libraryTab.rowCanceled()
        press.libraryTab.libDragging = false
        press.selection.keepOnRelease()
    }
    onDoubleClicked: function (mouse) {
        press.libraryTab.rowCanceled()
        press.libraryTab.libDragging = false
        if (press.activatesAlone && press.key !== null)
            press.selection.selectOnly(press.key)
        press.activated(!!(mouse.modifiers & Qt.ShiftModifier))
    }
}
