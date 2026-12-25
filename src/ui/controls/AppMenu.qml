import QtQuick
import QtQuick.Controls
import SeventhSlide

// A dropdown menu: the one menu face (dark, outlined, rounded) around a
// column of MenuItemRow / MenuHeading / MenuRule declared inside. Open it
// under ``anchorItem`` with ``openAt``; ``alignRight`` lines its right edge up
// with the anchor's (for buttons at the right of a row), otherwise its left.
//
// Items do not close the menu: the caller closes it in ``onTriggered``, and a
// checklist leaves it open.
//
// It closes on a press outside it, unless that is in ``typedIn``; one on
// ``opener`` does not open it again. It closes too when ``anchorItem`` is
// hidden (its page left, its window closed), as it would hang from nothing.
//
// A menu taller than ``maxHeight`` (by default, the window less a margin),
// or than the room on the side of the anchor it opens on, scrolls.
// ``keepAnchorClear`` keeps it off its anchor even when it would fit the
// window over it: a field's menu, which would hide what it narrows. One whose
// rows come and go as it is searched gives ``itemsTallest``, and stays on the
// side that has room for that.
//
// Over a modal, Up, Down, Home and End move the keys among the rows that can
// be picked, however they are nested, and Space, Return or Enter picks the one
// they are on; an icon grid's are ``columns`` across, and Left and Right move
// in it too. Over the operator window only Escape is the menu's.
Popup {
    id: menu
    default property alias items: column.data
    property Item anchorItem: null
    /// What toggles it, which does not hear the press that closes it.
    property Item opener: anchorItem
    /// What holds the text input of a field that searches this menu: the keys
    /// are there while it is open, not in the menu.
    property Item typedIn: null
    property bool alignRight: false
    /// Never over the anchor: on the roomier side, scrolling there if need be.
    property bool keepAnchorClear: false
    /// Never narrower than this; a field's menu passes the field's width.
    property real minWidth: 196
    /// Never taller than this; the items scroll past it.
    property real maxHeight: Overlay.overlay ? Overlay.overlay.height - 8 : 100000
    /// The tallest the items get while it is open; 0 for as they stand.
    property real itemsTallest: 0
    /// ``place`` put it over its anchor, not under it.
    property bool _above: false
    /// The room there for the items.
    readonly property real itemsRoom: Math.min(menu.maxHeight, menu._room) - menu.topPadding - menu.bottomPadding
    /// How many stand side by side: an icon grid's buttons; one, for rows.
    property int columns: 1
    /// The room on the side of the anchor ``place`` chose.
    property real _room: 100000

    parent: Overlay.overlay
    padding: 4
    modal: false
    dim: false
    // Holds the keyboard while open (unless ``typedIn`` does), so Escape closes
    // the menu and not the window under it; focus goes back where it was on close.
    focus: !menu.typedIn
    closePolicy: Popup.CloseOnEscape

    // Qt gives the keyboard back as a popup closes by focusing what had it
    // within its focus scope, which does not reach it inside one (a dialog's
    // page): the keyboard stays with the window's root, and what had it
    // misses its keys (a second Escape). As ``closed`` comes the focus is at
    // the root even when it had moved on while the menu was open (a row put
    // it in a field). So where it goes is settled as the menu starts to
    // close (back to what had it before, if the menu held it, else where it
    // went) and given there once closed, if it has fallen back.
    property Item _focusBefore: null
    property Item _focusAfter: null
    onAboutToShow: {
        menu._focusBefore = body.Window.activeFocusItem
        menu._at = -1
        // The keys start on none of the rows, not on the one they were on.
        if (!Modals.keysLive)
            body.focus = true
    }
    onAboutToHide: {
        const now = body.Window.activeFocusItem
        menu._focusAfter = menu._fellBack(now, menu._focusBefore) ? menu._focusBefore : now
    }
    onClosed: {
        const back = menu._focusAfter
        menu._focusBefore = null
        menu._focusAfter = null
        if (back && back.visible && menu._fellBack(body.Window.activeFocusItem, back))
            back.forceActiveFocus()
    }
    /// The focus is at ``now`` instead of ``from``: nowhere, in the menu or
    /// ``typedIn``, or at a scope round ``from`` (the window's root).
    function _fellBack(now, from) {
        if (!now)
            return true
        for (let i = now; i; i = i.parent) {
            if (i === body.parent || i === menu.typedIn)
                return true
        }
        for (let i = from ? from.parent : null; i; i = i.parent) {
            if (i === now)
                return true
        }
        return false
    }

    /// What the keys move among, in order: the rows and buttons under ``item``
    /// that are shown and on.
    function _stops(item) {
        let found = []
        for (const child of item.children) {
            if (!child.visible || !child.enabled)
                continue
            if (child instanceof MenuItemRow || child instanceof AppButton)
                found.push(child)
            else
                found = found.concat(menu._stops(child))
        }
        return found
    }
    /// Where among them the keys last went.
    property int _at: -1
    /// Move the keys as ``key`` says; whether it is a key that does.
    function _move(key) {
        const stops = menu._stops(column)
        const at = stops.indexOf(body.Window.activeFocusItem)
        const last = stops.length - 1
        let to = 0
        if (key === Qt.Key_Down)
            to = at < 0 ? 0 : at + menu.columns
        else if (key === Qt.Key_Up)
            to = at < 0 ? last : at - menu.columns
        else if (key === Qt.Key_Right && menu.columns > 1)
            to = at + 1
        else if (key === Qt.Key_Left && menu.columns > 1)
            to = at - 1
        else if (key === Qt.Key_End)
            to = last
        else if (key !== Qt.Key_Home)
            return false
        if (to >= 0 && to <= last) {
            menu._at = to
            stops[to].forceActiveFocus()
        }
        return true
    }
    // Rows made again as one is ticked (a checklist's) let go of the keys,
    // which fall to the popup: they go back to the row in its place.
    readonly property bool _adrift: menu.visible && !Modals.keysLive
                                    && body.Window.activeFocusItem === body.parent
    on_AdriftChanged: if (menu._adrift) Qt.callLater(menu._settle)
    function _settle() {
        if (!menu._adrift)
            return
        const stops = menu._stops(column)
        const back = stops[Math.min(menu._at, stops.length - 1)] ?? body
        back.forceActiveFocus()
    }

    // As wide as the widest item asks to be. Not column.implicitWidth: a
    // Column sizes from its children's widths, and they take the menu's.
    implicitWidth: Math.max(menu.minWidth, menu._itemsWidth + Style.scrollGutter(body)
                                           + menu.leftPadding + menu.rightPadding)
    readonly property real _itemsWidth: {
        let w = 0
        for (const child of column.children)
            w = Math.max(w, child.implicitWidth)
        return w
    }

    function openAt() {
        // Opened, laid out, then placed, all before a frame is drawn: rows that
        // just changed (a Repeater over options a setting moved), or are made
        // as the menu opens, count in the height only at the column's next
        // layout, and the menu would be placed for the old ones.
        menu.open()
        column.forceLayout()
        menu.place()
    }

    /// What a button that opens the menu does: opens it, or closes it when open.
    function toggle() {
        if (menu.visible)
            menu.close()
        else
            menu.openAt()
    }

    /// Under the anchor, or over it when at its tallest it fits only there.
    /// One that fits the window but neither side moves up over its anchor, all
    /// of it in sight, unless ``keepAnchorClear``; one taller than the window,
    /// or kept clear, takes the roomier side and scrolls there, so a long list
    /// never covers its field. Inside the window either way.
    function place() {
        const o = Overlay.overlay
        const a = menu.anchorItem
        if (!o || !a)
            return
        const p = a.mapToItem(o, 0, a.height)
        const top = a.mapToItem(o, 0, 0).y
        const w = menu.implicitWidth
        let x = menu.alignRight ? p.x + a.width - w : p.x
        x = Math.max(4, Math.min(x, o.width - w - 4))
        // From the items, not implicitHeight: that is what the room limits.
        const own = column.implicitHeight + menu.topPadding + menu.bottomPadding
        const full = Math.max(own, menu.itemsTallest + menu.topPadding + menu.bottomPadding)
        const wanted = Math.min(menu.maxHeight, full)
        const roomBelow = o.height - 4 - (p.y + 4)
        const roomAbove = top - 4 - 4
        // Above with all of it in sight: over the anchor, if it fits neither
        // side and may.
        const whole = full <= menu.maxHeight && (!menu.keepAnchorClear || full <= roomAbove)
        let room = 100000
        let y = p.y + 4
        const over = wanted > roomBelow && (whole || roomAbove > roomBelow)
        if (over) {
            if (!whole)
                room = Math.max(0, roomAbove)
            y = Math.max(4, top - 4 - Math.min(own, menu.maxHeight, room))
        } else if (wanted > roomBelow) {
            room = Math.max(0, roomBelow)
        }
        menu._above = over
        menu._foot = top - 4
        if (menu._room !== room)
            menu._room = room
        menu.x = x
        menu.y = y
    }
    // Rows that come or go while it is open (a list filling, a search) move
    // it, so it stays inside the window. Afterwards, not inside the change:
    // the room it sets changes the height again.
    onImplicitHeightChanged: if (menu.visible) Qt.callLater(menu.place)
    onImplicitWidthChanged: if (menu.visible) Qt.callLater(menu.place)
    /// Where one over its anchor ends. It keeps its foot there in the very
    /// frame its height changes, as one under its anchor keeps its top.
    property real _foot: 0
    onHeightChanged: if (menu.visible && menu._above) menu.y = Math.max(4, menu._foot - menu.height)

    /// The item it hangs from is hidden, itself or by what it is in.
    readonly property bool _anchorHidden: !!menu.anchorItem && !menu.anchorItem.visible
    on_AnchorHiddenChanged: if (menu._anchorHidden) menu.close()

    background: Rectangle {
        radius: Style.radiusLarge
        color: Style.menuBg
        border.color: Style.menuEdge
    }

    // Closes the menu on a press outside it. Popup.CloseOnPressOutside will
    // not do: Qt closes the popup, then hands the same press to the item
    // under it, and a button that toggles the menu opens it straight back up.
    // So a press on ``opener`` stops here, and any other goes on to what it
    // landed on.
    //
    // It covers the window under the popups while the menu is open, and is in
    // the overlay (the menu's own parent) only then. Parked there while
    // closed, it left the overlay as the item under the pointer in the
    // controls' tests, and clicks on the page never arrived.
    property MouseArea _dismiss: MouseArea {
        id: dismiss

        function hits(item, mouse) {
            return !!item && item.visible && item.contains(dismiss.mapToItem(item, mouse.x, mouse.y))
        }

        parent: menu.visible ? menu.parent : null
        anchors.fill: parent
        z: -1
        acceptedButtons: Qt.AllButtons
        onPressed: function (mouse) {
            const typing = dismiss.hits(menu.typedIn, mouse)
            mouse.accepted = !typing && dismiss.hits(menu.opener, mouse)
            if (!typing)
                menu.close()
        }
    }
    /// The items are taller than ``maxHeight``, or the room, allows.
    readonly property bool _scrolls: column.implicitHeight > menu.itemsRoom
    // The bar is made only while the items scroll. One attached from the
    // start saw the closed menu's empty body as overflowing and kept its
    // gutter (and a track) on menus that fit.
    on_ScrollsChanged: menu._syncBar()
    Component.onCompleted: menu._syncBar()
    function _syncBar() {
        const bar = body.ScrollBar.vertical
        if (menu._scrolls && !bar) {
            body.ScrollBar.vertical = barComponent.createObject(body)
        } else if (!menu._scrolls && bar) {
            body.ScrollBar.vertical = null
            bar.destroy()
            body.contentY = 0
        }
    }
    Component {
        id: barComponent
        AppScrollBar {}
    }

    contentItem: Flickable {
        id: body
        implicitHeight: Math.min(column.implicitHeight, menu.itemsRoom)
        contentWidth: width - Style.scrollGutter(body)
        contentHeight: column.implicitHeight
        clip: menu._scrolls
        interactive: menu._scrolls
        boundsBehavior: Flickable.StopAtBounds
        focus: true
        Accessible.role: Accessible.PopupMenu

        // Tab goes nowhere: over a modal it would leave the menu open and
        // walk the window under it.
        Keys.onPressed: function (event) {
            event.accepted = !Modals.keysLive
                             && (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab
                                 || menu._move(event.key))
        }

        Column {
            id: column
            width: body.width - Style.scrollGutter(body)
        }
    }
}
