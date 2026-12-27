import QtQuick
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// A library list row under the pointer: a press selects in the tab's
// ``marqueeSelection`` by its rules, a drag carries the selection away, and
// a double-click is ``activated``. Where a drag goes is the tab's: by default
// to the service column or a stack's tab (``dragStarted``: the tab begins it
// with what it carries; Shift held at a tab's drop sends it live), and a
// media tab's own moves in its folders (MediaBrowserItem). A press gives the
// tab the keys.
ClickArea {
    id: press
    required property LibraryTab libraryTab
    readonly property ListSelection selection: press.libraryTab.marqueeSelection
    /// The row's key in ``selection``; null for a row it does not hold (a
    /// press then leaves the selection alone).
    required property var key
    /// A drag may start (Bibles: only while it has somewhere to go).
    property bool canDrag: true
    /// A double-click selects the row alone before it is ``activated``.
    property bool activatesAlone: true

    property real _pressX: 0
    property real _pressY: 0
    property real _pressMs: 0

    /// The press selected: how ``selection`` took it ("select", "keep",
    /// "toggle", "range"), or "none" for a row with no key.
    signal rowPressed(string mode)
    /// The drag begins at ``x``, ``y`` here.
    signal dragStarted(real x, real y)
    signal activated(bool live)

    preventStealing: true

    onPressed: function (mouse) {
        const tab = press.libraryTab
        tab.panel.clearFieldFocus()
        tab.libDragging = false
        press._pressX = mouse.x
        press._pressY = mouse.y
        press._pressMs = Date.now()
        press.rowPressed(press.key === null ? "none"
                                            : press.selection.press(press.key, mouse.modifiers))
        tab.forceActiveFocus()
    }
    onPositionChanged: function (mouse) {
        if (!press.pressed)
            return
        const tab = press.libraryTab
        if (tab.libDragging) {
            tab.rowDragMoved(press, mouse.x, mouse.y)
            return
        }
        if (!MultiSelect.shouldStartDrag(mouse.x - press._pressX, mouse.y - press._pressY,
                                         Style.dragStart * 2, Date.now() - press._pressMs))
            return
        if (!press.canDrag)
            return
        press.selection.keepOnRelease()
        tab.libDragging = true
        press.dragStarted(mouse.x, mouse.y)
        tab.rowDragMoved(press, mouse.x, mouse.y)
    }
    onReleased: function (mouse) {
        if (!press.libraryTab.libDragging)
            press.selection.release()
        press.libraryTab.rowReleased(press, mouse.x, mouse.y,
                                     !!(mouse.modifiers & Qt.ShiftModifier))
        press.libraryTab.libDragging = false
    }
    onCanceled: {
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
