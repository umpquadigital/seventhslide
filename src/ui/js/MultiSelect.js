.pragma library

function isToggle(modifiers) {
    return !!(modifiers & Qt.ControlModifier) || !!(modifiers & Qt.MetaModifier)
}

function isRange(modifiers) {
    return !!(modifiers & Qt.ShiftModifier)
}

function containsId(arr, id) {
    return arr.some(other => Number(other) === Number(id))
}

function uniqueSortedInts(arr) {
    return [...new Set((arr || []).map(Number).filter(n => n > 0))].sort((a, b) => a - b)
}

/// Merge adjacent integers into inclusive {start, end} runs (1,2,3,7,9 -> 1-3, 7, 9).
function consecutiveRuns(arr) {
    const nums = uniqueSortedInts(arr)
    const runs = []
    for (let i = 0; i < nums.length; ) {
        const start = nums[i]
        let end = start
        let j = i + 1
        while (j < nums.length && nums[j] === end + 1) {
            end = nums[j]
            ++j
        }
        runs.push({ start: start, end: end })
        i = j
    }
    return runs
}

function passedThreshold(dx, dy, t) {
    return (dx * dx + dy * dy) >= (t * t)
}

/// Start a drag only after a deliberate move. Brief clicks and the two
/// presses of a double-click often jitter a few pixels; those must not arm
/// a service ghost. In the first 120 ms a larger distance is required so a
/// fast flick still counts as a drag.
function shouldStartDrag(dx, dy, threshold, pressAgeMs) {
    return passedThreshold(dx, dy, pressAgeMs < 120 ? threshold * 2 : threshold)
}

function modelValue(model, row, role) {
    if (!model || row < 0 || row >= model.rowCount())
        return null
    return model.data(model.index(row, 0), role)
}

function firstIndexFromY(view, x, y, yEnd) {
    const dir = yEnd >= y ? 1 : -1
    const maxSteps = 500
    let yy = y
    for (let n = 0; n < maxSteps; ++n) {
        const idx = view.indexAt(x, yy)
        if (idx >= 0)
            return idx
        if ((dir > 0 && yy >= yEnd) || (dir < 0 && yy <= yEnd))
            break
        yy += dir * 4
    }
    return -1
}

function listIndexRangeInContent(view, x1, y1, x2, y2) {
    if (!view || view.count <= 0)
        return []
    const top = Math.min(y1, y2)
    const bot = Math.max(y1, y2)
    const midX = (x1 + x2) / 2
    const x = Math.max(view.contentX + 4,
                       Math.min(view.contentX + Math.max(8, view.width - 8), midX))
    let start = firstIndexFromY(view, x, top, bot)
    let end = firstIndexFromY(view, x, bot, top)
    if (start < 0 && end < 0)
        return []
    if (start < 0)
        start = end
    if (end < 0)
        end = start
    const a = Math.min(start, end)
    const b = Math.max(start, end)
    const rows = []
    for (let i = a; i <= b; ++i)
        rows.push(i)
    return rows
}

function rectsIntersect(ax, ay, aw, ah, bx, by, bw, bh) {
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by
}

function isOverListRow(view, vx, vy) {
    if (!view)
        return false
    if (vx < 0 || vy < 0 || vx >= view.width || vy >= view.height)
        return false
    const item = view.itemAt(vx + view.contentX, vy + view.contentY)
    if (!item)
        return false
    const ix = vx + view.contentX
    const iy = vy + view.contentY
    return ix >= item.x && ix < item.x + item.width
            && iy >= item.y && iy < item.y + item.height
}

/// Scroll ``view`` a step when the pointer is within ``edge`` of its top or
/// bottom (``viewPos`` is its y in the view), or with ``across``, of its left
/// or right (``viewPos`` is its x). Returns whether it scrolled. It scrolls
/// within the view's content, which a list scrolled far may start short of 0
/// or past it (its origin).
function autoScrollView(view, viewPos, edge, step, across) {
    if (!view)
        return false
    const e = edge || 28
    const s = step || 12
    const length = across ? view.width : view.height
    const at = across ? view.contentX : view.contentY
    const min = across ? view.originX : view.originY
    const room = Math.max(0, (across ? view.contentWidth : view.contentHeight) - length)
    if (room <= 0)
        return false
    let next = at
    if (viewPos < e)
        next = Math.max(min, at - s)
    else if (viewPos > length - e)
        next = Math.min(min + room, at + s)
    if (next === at)
        return false
    if (across)
        view.contentX = next
    else
        view.contentY = next
    return true
}
