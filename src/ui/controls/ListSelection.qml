import QtQuick
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// Which rows of a list are selected, and how the mouse changes that - the
// same rules in every list:
//   click             selects just that row
//   Ctrl+click        adds or removes that row
//   Shift+click       selects from the anchor (the last row clicked) to here
//   Ctrl+Shift+click  adds that range
//   a plain press on a selected row keeps the selection while pressed (it can
//   be dragged) and narrows it to that row on release
//   drag on empty space draws a marquee; with Ctrl it adds to the selection
//
// Rows are named by key (an id, a filename, ...), so a selection survives the
// model resetting under it. A row's key is its ``keyRole`` value; a list whose
// rows need a composite key overrides keyOf(). A row whose key is null (or
// a negative id, or an empty string), or one hidden, cannot be selected.
QtObject {
    id: sel

    /// The rows.
    property var model: null
    /// The model role that names a row, by the model's enum (e.g.
    /// ``SongListModel.SongIdRole``). Required, so a list cannot forget it; a
    /// list that overrides keyOf() sets it to -1.
    required property int keyRole
    /// The roles a row's key is read from: a change to others leaves the
    /// keys as they were. Empty when any change may change a key (a list
    /// whose keyOf() reads what it likes).
    property var keyRoles: sel.keyRole >= 0 ? [sel.keyRole] : []
    /// Keep keys in row order rather than in the order they were picked.
    property bool rowOrder: false
    /// The view a marquee is drawn in (its content coordinates).
    property Flickable view: null
    /// For a GridView of tiles: its columns, and a tile's size in its cell
    /// (the rest of the cell is the gap between tiles). 0 columns for a
    /// ListView, whose rows are found by position.
    property int tileColumns: 0
    property real tileWidth: 0
    property real tileHeight: 0

    /// The selected keys, as an array and as a set (``contains``). The set is
    /// assigned first, so what wakes on ``keys`` finds it current.
    property var keys: []
    property var keyIndex: new Set()
    /// Each key's row and the model they were read from, made when first
    /// asked for once the rows changed (a JS object, changed in place: a
    /// lookup inside a binding writes no property).
    readonly property var rowCache: ({ rows: null, model: null })
    /// The row last picked: what a one-row action acts on. Always one of
    /// ``keys``; null exactly when nothing is selected.
    property var current: null
    /// Where a Shift range starts.
    property var anchor: null

    /// A plain press landed on a selected row: on release, select only it.
    property var narrowOnRelease: null

    property bool marqueeActive: false
    property bool marqueeAdditive: false
    property real marqueeX1: 0
    property real marqueeY1: 0
    property real marqueeX2: 0
    property real marqueeY2: 0
    property var marqueeBase: []

    /// The keys or current row changed.
    signal changed()

    function rowCount() {
        return sel.model ? sel.model.rowCount() : 0
    }

    /// The rows changed: each key's row is read again when next asked for.
    function rowsChanged() {
        sel.rowCache.rows = null
    }
    onModelChanged: sel.rowsChanged()
    onKeyRolesChanged: sel.rowsChanged()

    property Connections rowsWatch: Connections {
        // A list model's changes; a JS array is a new array, a new model.
        target: sel.model && typeof sel.model.rowCount === "function" ? sel.model : null
        function onModelReset() { sel.rowsChanged() }
        function onRowsInserted() { sel.rowsChanged() }
        function onRowsRemoved() { sel.rowsChanged() }
        function onRowsMoved() { sel.rowsChanged() }
        function onLayoutChanged() { sel.rowsChanged() }
        function onDataChanged(topLeft, bottomRight, roles) {
            const keyed = sel.keyRoles
            if (!keyed.length || !roles || !roles.length) {
                sel.rowsChanged()
                return
            }
            for (let i = 0; i < roles.length; ++i) {
                if (keyed.indexOf(roles[i]) >= 0) {
                    sel.rowsChanged()
                    return
                }
            }
        }
    }

    /// Each key's row (the first row with that key), read once per change
    /// of the rows. A new model is read afresh even before onModelChanged
    /// has run (a binding can ask first).
    function rowsByKey() {
        let rows = sel.rowCache.rows
        if (rows && sel.rowCache.model === sel.model)
            return rows
        rows = new Map()
        const n = sel.rowCount()
        for (let r = 0; r < n; ++r) {
            const k = sel.keyOf(r)
            if (k !== null && k !== undefined && !rows.has(k))
                rows.set(k, r)
        }
        sel.rowCache.rows = rows
        sel.rowCache.model = sel.model
        return rows
    }

    /// Row ``row`` is hidden by the view: it cannot be selected, so a range
    /// or a marquee passes over it. A list that hides rows overrides this,
    /// and calls rowsChanged when what it hides changes.
    function rowHidden(row) {
        return false
    }

    /// The key of row ``row``, or null when that row cannot be selected.
    function keyOf(row) {
        if (!sel.model || row < 0 || row >= sel.model.rowCount() || sel.rowHidden(row))
            return null
        const k = sel.model.data(sel.model.index(row, 0), sel.keyRole)
        if (k === undefined || k === null || k === "" || (typeof k === "number" && k < 0))
            return null
        return k
    }

    /// The rows a marquee box (content coordinates of ``view``) covers. In a
    /// grid, the tiles it touches, the gaps between them aside, worked out
    /// from the cells: what is scrolled away has no tile to look at.
    function rowsInBox(x1, y1, x2, y2) {
        if (sel.tileColumns <= 0 || !sel.view)
            return MultiSelect.listIndexRangeInContent(sel.view, x1, y1, x2, y2)
        const rows = []
        const n = sel.rowCount()
        const cols = sel.tileColumns
        const cw = sel.view.cellWidth
        const ch = sel.view.cellHeight
        if (n <= 0 || cw <= 0 || ch <= 0)
            return rows
        const x = Math.min(x1, x2) - sel.view.originX
        const y = Math.min(y1, y2) - sel.view.originY
        const w = Math.abs(x2 - x1)
        const h = Math.abs(y2 - y1)
        const lines = Math.ceil(n / cols)
        const firstLine = Math.max(0, Math.floor(y / ch))
        const lastLine = Math.min(lines - 1, Math.floor((y + h) / ch))
        const firstCol = Math.max(0, Math.floor(x / cw))
        const lastCol = Math.min(cols - 1, Math.floor((x + w) / cw))
        for (let line = firstLine; line <= lastLine; ++line) {
            for (let col = firstCol; col <= lastCol; ++col) {
                const row = line * cols + col
                if (row >= n)
                    break
                if (MultiSelect.rectsIntersect(x, y, w, h, col * cw, line * ch,
                                               sel.tileWidth, sel.tileHeight))
                    rows.push(row)
            }
        }
        return rows
    }

    function rowOfKey(key) {
        if (key === null || key === undefined)
            return -1
        const row = sel.rowsByKey().get(key)
        return row === undefined ? -1 : row
    }

    function contains(key) {
        return key !== null && key !== undefined && sel.keyIndex.has(key)
    }

    /// Select ``keys`` (duplicates and nulls dropped). ``current`` defaults
    /// to the last key; ``anchor`` is left alone unless given.
    function set(keys, current, anchor) {
        const next = []
        const seen = new Set()
        for (let i = 0; i < keys.length; ++i) {
            const k = keys[i]
            if (k !== null && k !== undefined && !seen.has(k)) {
                seen.add(k)
                next.push(k)
            }
        }
        if (sel.rowOrder) {
            // Keys with no row last.
            const rows = sel.rowsByKey()
            const rank = k => rows.has(k) ? rows.get(k) : Infinity
            next.sort(function (a, b) {
                const ra = rank(a)
                const rb = rank(b)
                return ra === rb ? 0 : (ra < rb ? -1 : 1)
            })
        }
        sel.keyIndex = seen
        sel.keys = next
        sel.current = (current !== undefined && current !== null && seen.has(current))
                ? current : (next.length ? next[next.length - 1] : null)
        if (anchor !== undefined)
            sel.anchor = anchor
        sel.changed()
    }

    function clear() {
        sel.narrowOnRelease = null
        sel.set([], null, null)
    }

    function selectOnly(key) {
        sel.set([key], key, key)
    }

    function toggle(key) {
        const next = sel.keys.slice()
        const at = next.indexOf(key)
        if (at >= 0)
            next.splice(at, 1)
        else
            next.push(key)
        sel.set(next, key, key)
    }

    /// Select the rows from the anchor to ``key``; with ``additive``, on top
    /// of what is selected. The anchor stays.
    function extendTo(key, additive) {
        const to = sel.rowOfKey(key)
        if (to < 0)
            return
        let from = sel.rowOfKey(sel.anchor)
        if (from < 0)
            from = to
        const next = additive ? sel.keys.slice() : []
        for (let r = Math.min(from, to); r <= Math.max(from, to); ++r)
            next.push(sel.keyOf(r))
        sel.set(next, key)
    }

    /// A press on the row named ``key``, with the keyboard ``modifiers`` held.
    /// Returns what it did: "range", "toggle", "keep" (a selected row, kept
    /// for a drag) or "select".
    function press(key, modifiers) {
        sel.narrowOnRelease = null
        const toggle = MultiSelect.isToggle(modifiers)
        if (MultiSelect.isRange(modifiers) && sel.rowOfKey(sel.anchor) >= 0) {
            sel.extendTo(key, toggle)
            return "range"
        }
        if (toggle) {
            sel.toggle(key)
            return "toggle"
        }
        if (sel.contains(key)) {
            sel.narrowOnRelease = key
            return "keep"
        }
        sel.selectOnly(key)
        return "select"
    }

    /// The press ended without a drag.
    function release() {
        const key = sel.narrowOnRelease
        sel.narrowOnRelease = null
        if (key !== null && key !== undefined)
            sel.selectOnly(key)
    }

    /// The press became a drag (or was canceled): the selection stays.
    function keepOnRelease() {
        sel.narrowOnRelease = null
    }

    /// Start a marquee at (``x``, ``y``) in ``item``.
    function beginMarquee(item, x, y, additive) {
        if (!sel.view)
            return
        const p = item.mapToItem(sel.view.contentItem, x, y)
        sel.narrowOnRelease = null
        sel.marqueeAdditive = additive
        sel.marqueeBase = additive ? sel.keys.slice() : []
        sel.marqueeX1 = p.x
        sel.marqueeY1 = p.y
        sel.marqueeX2 = p.x
        sel.marqueeY2 = p.y
        sel.marqueeActive = true
        sel.updateMarquee(item, x, y)
    }

    /// The marquee's corner moved to (``x``, ``y``) in ``item``.
    function updateMarquee(item, x, y) {
        if (!sel.marqueeActive || !sel.view)
            return
        const p = item.mapToItem(sel.view.contentItem, x, y)
        sel.marqueeX2 = p.x
        sel.marqueeY2 = p.y
        MultiSelect.autoScrollView(sel.view, item.mapToItem(sel.view, x, y).y)
        const rows = sel.rowsInBox(sel.marqueeX1, sel.marqueeY1, sel.marqueeX2, sel.marqueeY2)
        const next = sel.marqueeBase.slice()
        let last = null
        for (let i = 0; i < rows.length; ++i) {
            const k = sel.keyOf(rows[i])
            if (k === null || k === undefined)
                continue
            next.push(k)
            last = k
        }
        sel.set(next, last, last)
    }

    function endMarquee() {
        sel.marqueeActive = false
        sel.marqueeAdditive = false
    }
}
