pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import SeventhSlide

// A window over the app's own: a scrim across the window it is in, and on it
// the window's card, a WindowShell declared inside. ``open`` shows it. While
// it is open it holds the keys, starting on the window itself; closing hands
// them back to what held them before, or to ``returnFocusTo`` once that is
// gone or hidden.
//
// Escape and a click on the scrim are ``cancel()``, as the card's Cancel
// should be: ``dismissInner()`` first lets go of what the window has in hand
// (a picker over it, a drag, an open menu), and only when there was nothing,
// ``requestCancel()`` closes it, asking first through its discard confirm
// when ``hasChanges()``. A window gives its own ``hasChanges``,
// ``dismissInner`` and ``close`` by declaring functions of those names.
//
//   ModalWindow { id: root; discardName: "fooDiscardConfirm"
//                 function hasChanges() { return draft !== saved }
//                 WindowShell { onCanceled: root.cancel(); onAccepted: root.save() } }
FocusScope {
    id: modal

    property bool open: false
    /// Over the whole window it is in; off, over the item it is in.
    property bool coverWindow: true
    property color scrimTint: Style.sheetScrim
    /// Where the keys go on closing when what held them before is gone.
    property Item returnFocusTo: null
    /// The discard confirm's objectName, for tests, and its words.
    property alias discardName: discardConfirm.objectName
    property alias discardBlurb: discardConfirm.blurb

    /// What held the keys when it opened.
    property Item _restoreFocus: null

    /// Whether closing now would lose anything.
    function hasChanges() {
        return false
    }

    /// Let go of what is in hand; true when there was something.
    function dismissInner() {
        return false
    }

    /// Close at once, keeping nothing.
    function close() {
        modal.open = false
    }

    /// Close, asking first when that would lose anything.
    function requestCancel() {
        if (modal.hasChanges())
            discardConfirm.open = true
        else
            modal.close()
    }

    /// The operator's Cancel: what is in hand first, then the window.
    function cancel() {
        if (!modal.dismissInner())
            modal.requestCancel()
    }

    visible: modal.open
    z: Style.sheetZ
    parent: modal.coverWindow && Window.window ? Window.window.contentItem : parent
    width: visible && parent ? parent.width : 0
    height: visible && parent ? parent.height : 0

    onOpenChanged: {
        if (modal.open) {
            modal._restoreFocus = modal.Window.activeFocusItem
            modal.forceActiveFocus()
            // The keys start on the window, not on a field it held last time:
            // each item let go of hands them to the scope it is in.
            for (let held = modal.Window.activeFocusItem, n = 0; held && held !== modal && n < 16;
                 held = modal.Window.activeFocusItem, ++n)
                held.focus = false
            return
        }
        discardConfirm.open = false
        const before = modal._restoreFocus
        const back = before && before.visible ? before : modal.returnFocusTo
        modal._restoreFocus = null
        // Let go first, so a scope this window is in no longer hands the keys
        // to it.
        modal.focus = false
        if (back)
            back.forceActiveFocus()
    }

    Keys.onEscapePressed: function (event) {
        modal.cancel()
        event.accepted = true
    }

    ModalScrim {
        anchors.fill: parent
        tint: modal.scrimTint
        onClicked: modal.cancel()
    }

    DiscardConfirm {
        id: discardConfirm
        blurb: qsTr("Closing the window now loses what you have not saved.")
        onOpenChanged: {
            if (!discardConfirm.open && modal.open)
                modal.forceActiveFocus()
        }
        onAccepted: modal.close()
    }
}
