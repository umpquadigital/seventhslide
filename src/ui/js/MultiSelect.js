.pragma library

function isToggle(modifiers) {
    return !!(modifiers & Qt.ControlModifier) || !!(modifiers & Qt.MetaModifier)
}

function isRange(modifiers) {
    return !!(modifiers & Qt.ShiftModifier)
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

/// Start a drag only after a deliberate move. Brief clicks and the two
/// presses of a double-click often jitter a few pixels; those must not arm
/// a service ghost. In the first 120 ms a larger distance is required so a
/// fast flick still counts as a drag.
function shouldStartDrag(dx, dy, threshold, pressAgeMs) {
    const far = pressAgeMs < 120 ? threshold * 2 : threshold
    return dx * dx + dy * dy >= far * far
}

function modelValue(model, row, role) {
    if (!model || row < 0 || row >= model.rowCount())
        return null
    return model.data(model.index(row, 0), role)
}

/// The rows ``view`` has made that are between the heights ``y1`` and ``y2``
/// of its content.
function rowsBetween(view, y1, y2) {
    const top = Math.min(y1, y2)
    const bottom = Math.max(y1, y2)
    const rows = []
    for (let i = 0; i < view.count; ++i) {
        const item = view.itemAtIndex(i)
        if (!item)
            continue
        if (item.y > bottom)
            break
        if (item.y + item.height > top)
            rows.push(i)
    }
    return rows
}

function rectsIntersect(ax, ay, aw, ah, bx, by, bw, bh) {
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by
}

function isOverListRow(view, vx, vy) {
    if (vx < 0 || vy < 0 || vx >= view.width || vy >= view.height)
        return false
    const x = vx + view.contentX
    const y = vy + view.contentY
    const item = view.itemAt(x, y)
    // A grid's cell holds a gap as well.
    return !!item && x < item.x + item.width && y < item.y + item.height
}

/// Scroll ``view`` a step when the pointer is within ``edge`` of its top or
/// bottom (``viewPos`` is its y in the view), or with ``across``, of its left
/// or right (``viewPos`` is its x). It scrolls within the view's content,
/// which a list scrolled far may start short of 0 or past it (its origin).
function autoScrollView(view, viewPos, edge = 28, step = 12, across = false) {
    const length = across ? view.width : view.height
    const at = across ? view.contentX : view.contentY
    const min = across ? view.originX : view.originY
    const room = Math.max(0, (across ? view.contentWidth : view.contentHeight) - length)
    if (room <= 0)
        return
    let next = at
    if (viewPos < edge)
        next = Math.max(min, at - step)
    else if (viewPos > length - edge)
        next = Math.min(min + room, at + step)
    if (next === at)
        return
    if (across)
        view.contentX = next
    else
        view.contentY = next
}
