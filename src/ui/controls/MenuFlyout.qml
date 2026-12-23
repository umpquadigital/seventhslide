import QtQuick
import QtQuick.Controls
import SeventhSlide

// A submenu of an AppMenu, shared by the rows that have it as their
// ``flyout``. It opens beside the row the pointer rests on (``row``), and
// closes a moment after the pointer has left both. A press on the row's arrow
// opens it at once; opened by touch, it stays until the menu closes.
//
// It opens on the row's right, or on its left where the window has no room.
// Its items are MenuItemRow / MenuRule, and picking one does not close it. It
// takes no keys: over the operator window a menu has only Escape.
Popup {
    id: flyout
    default property alias items: column.data
    /// The row it is beside, or was last.
    property Item row: null

    /// The row the pointer is on.
    property Item _pointed: null
    /// Opened by touch: it stays with no pointer on it.
    property bool _held: false
    readonly property bool _rowShown: !!flyout.row && flyout.row.visible

    parent: Overlay.overlay
    padding: 4
    modal: false
    dim: false
    closePolicy: Popup.NoAutoClose

    onClosed: flyout._held = false
    // The menu closed.
    on_RowShownChanged: {
        if (!flyout._rowShown)
            flyout.close()
    }

    /// The pointer came to ``row`` or left it (``hovered``).
    function follow(row, hovered) {
        if (hovered)
            flyout._pointed = row
        else if (flyout._pointed === row)
            flyout._pointed = null
        settle.restart()
    }

    property Timer _settle: Timer {
        id: settle
        interval: 200
        onTriggered: {
            if (flyout._pointed && !(flyout.visible && flyout.row === flyout._pointed))
                flyout.openBeside(flyout._pointed, false)
            else if (!flyout._pointed && !over.hovered && !flyout._held)
                flyout.close()
        }
    }

    function openBeside(row, byTouch) {
        const o = flyout.parent
        if (!o || !row.visible)
            return
        flyout.row = row
        flyout._held = byTouch
        column.forceLayout()
        const p = row.mapToItem(o, 0, 0)
        // Past the menu's padding (4), its border over the menu's.
        const right = p.x + row.width + 3
        const w = flyout.implicitWidth
        flyout.x = right + w <= o.width - 4 ? right : Math.max(4, p.x - 3 - w)
        // Its first item level with the row.
        flyout.y = Math.max(4, Math.min(p.y - flyout.topPadding,
                                        o.height - flyout.implicitHeight - 4))
        flyout.open()
    }

    implicitWidth: {
        let w = 120
        for (const child of column.children)
            w = Math.max(w, child.implicitWidth)
        return w + flyout.leftPadding + flyout.rightPadding
    }

    background: Rectangle {
        radius: Style.radiusLarge
        color: Style.menuBg
        border.color: Style.menuEdge
    }

    contentItem: Item {
        implicitHeight: column.implicitHeight
        Accessible.role: Accessible.PopupMenu

        HoverHandler {
            id: over
            // The padding too, which the pointer crosses on the way in.
            margin: flyout.padding
            onHoveredChanged: settle.restart()
        }
        Column {
            id: column
            width: parent.width
        }
    }
}
