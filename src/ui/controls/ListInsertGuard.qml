import QtQuick

// Keeps a ListView's rows close up when its model inserts or moves rows in
// place. Qt's ListView (6.8 to 6.12; QQuickListViewPrivate::
// applyInsertionChange, where ``insertionIdx < visibleIndex``) lays out a row
// inserted among the rows it keeps made out of sight above the view wrongly,
// and leaves an empty slot a row high there. So before a change at or above
// the first row showing, those rows go, and they are made again once the view
// has laid the change out. Not while the view is held still (a drag or a
// marquee): the row pressed may be one of them, and letting go of it would
// end what it does. A view that keeps its pressed row made has no such row
// (``keepsPressedRow``).
QtObject {
    id: guard
    /// The ListView whose model this watches.
    required property ListView view
    /// The row pressed is the view's current one, which it never lets go of.
    property bool keepsPressedRow: false
    /// The view's cacheBuffer while a change is laid out without it; -1 when
    /// none is.
    property int keptBuffer: -1

    /// Let go of the rows out of sight before a change at ``row``, unless it
    /// is below the first row showing.
    function letGoBefore(row) {
        if (guard.keptBuffer >= 0)
            return
        const v = guard.view
        const x = v.contentX + v.width / 2
        // The first row showing, or the one after the spacing at the top.
        const first = Math.max(v.indexAt(x, v.contentY), v.indexAt(x, v.contentY + v.spacing))
        if (first >= 0 && row > first)
            return
        guard.keptBuffer = v.cacheBuffer
        // A folded panel's list has a negative height, its margins being all
        // there is of it. Without a buffer to make up for that, the view has no
        // room to make a row that comes in at the top, and puts it out of sight
        // above.
        v.cacheBuffer = Math.max(0, -v.height)
        Qt.callLater(guard.restore)
    }

    function restore() {
        if (guard.keptBuffer < 0)
            return
        guard.view.forceLayout()
        guard.view.cacheBuffer = guard.keptBuffer
        guard.keptBuffer = -1
    }

    // A property, as a QtObject has no default property to hold it.
    readonly property Connections modelWatch: Connections {
        target: guard.view.model
        enabled: guard.keepsPressedRow || guard.view.interactive
        function onRowsAboutToBeRemoved(parent, first) { guard.letGoBefore(first) }
        function onRowsAboutToBeInserted(parent, first) { guard.letGoBefore(first) }
        function onRowsAboutToBeMoved(parent, first, last, destination, row) {
            guard.letGoBefore(Math.min(first, row))
        }
    }
}
