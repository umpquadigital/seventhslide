.pragma library

// Drag-to-reorder arithmetic every list shares: where a pointer would drop a
// row, and where the row then lands. A slot ``insertBefore`` is in
// [0, count]: before row i, or count for after the last one.

/// The slot under ``y`` in a list of equal rows ``rowHeight`` apart plus
/// ``gap``, ``y`` measured from the first row's top. The upper half of a row
/// drops before it, the lower half after it.
function slotByPitch(count, rowHeight, gap, y) {
    if (count <= 0 || y <= 0)
        return 0
    const pitch = rowHeight + gap
    const i = Math.min(count - 1, Math.floor(y / pitch))
    return y > i * pitch + rowHeight / 2 ? i + 1 : i
}

/// The slot under ``along`` in ``view``, a ListView whose rows may differ in
/// length: a place in its content, down it, or across it where it is
/// horizontal. The spacing between two rows drops between them; before the
/// first row is before it, and past the last row after it. The first row need
/// not start at 0: a view scrolled far places its rows by their sizes as it
/// learns them. From past an end with rows out of sight there, it is the slot
/// at the edge of what shows.
function slotInView(view, along) {
    const across = view.orientation === Qt.Horizontal
    const top = across ? view.contentX : view.contentY
    const foot = top + (across ? view.width : view.height)
    if (along < top)
        along = top
    else if (along > foot && !(across ? view.atXEnd : view.atYEnd))
        along = foot
    const start = row => across ? row.x : row.y
    const first = view.count > 0 ? view.itemAtIndex(0) : null
    const origin = across ? view.originX : view.originY
    if (view.count <= 0 || along <= (first ? start(first) : origin))
        return 0
    // Across, at the top: cards may be shorter than the list.
    const indexAt = at => across ? view.indexAt(at, 1) : view.indexAt(view.width / 2, at)
    const i = indexAt(along)
    if (i < 0) {
        const before = indexAt(along - view.spacing)
        return before < 0 ? view.count : before + 1
    }
    const row = view.itemAtIndex(i)
    return along - start(row) > (across ? row.width : row.height) / 2 ? i + 1 : i
}

/// The index row ``from`` ends up at when dropped in slot ``insertBefore``,
/// or -1 when it would not move (or either is out of range).
function landing(from, insertBefore, count) {
    if (from < 0 || from >= count || insertBefore < 0 || insertBefore > count)
        return -1
    const to = insertBefore > from ? insertBefore - 1 : insertBefore
    return to === from ? -1 : to
}

/// Where the item at ``index`` is once ``moved`` has put item ``from`` at
/// ``to``: the moved item follows the move, the ones between shift by one.
function indexAfterMove(index, from, to) {
    if (index === from)
        return to
    if (from < index && index <= to)
        return index - 1
    if (to <= index && index < from)
        return index + 1
    return index
}

/// Where the item at ``index`` is once items ``first``..``last`` have moved
/// to slot ``insertBefore`` (as a model's ``rowsMoved`` says): the moved ones
/// follow the move, the ones they pass shift by their number. -1 stays -1.
function indexAfterRowsMoved(index, first, last, insertBefore) {
    const span = last - first + 1
    if (index < 0)
        return index
    if (index >= first && index <= last)
        return insertBefore > last ? index + insertBefore - last - 1 : index - (first - insertBefore)
    if (insertBefore > last && index > last && index < insertBefore)
        return index - span
    if (insertBefore < first && index >= insertBefore && index < first)
        return index + span
    return index
}

/// ``ordered`` (ids) with those in ``moving`` taken out and put back as one
/// block, in their order in ``ordered``, at slot ``insertBefore`` of
/// ``ordered`` (held to [0, length]). Ids compare as numbers. Null when none
/// of ``moving`` is in ``ordered``.
function movedBlock(ordered, moving, insertBefore) {
    const lifted = new Set(moving.map(Number))
    const block = ordered.filter(id => lifted.has(Number(id)))
    if (!block.length)
        return null
    const at = Math.max(0, Math.min(ordered.length, insertBefore))
    const stays = id => !lifted.has(Number(id))
    return [...ordered.slice(0, at).filter(stays), ...block, ...ordered.slice(at).filter(stays)]
}

/// A copy of ``list`` with its item ``from`` moved to index ``to``.
function moved(list, from, to) {
    const out = list.slice()
    const item = out.splice(from, 1)[0]
    out.splice(to, 0, item)
    return out
}

/// The row a list's up and down arrows act on: ``picked``'s place in
/// ``keys``, or the first row's while none is picked; -1 in an empty list.
function shownIndex(keys, picked) {
    return keys.length ? Math.max(0, keys.indexOf(picked)) : -1
}

/// Whether row ``index`` of ``count`` can move ``step`` rows (-1 up, 1 down)
/// and stay in the list.
function canStep(index, count, step) {
    const to = index + step
    return index >= 0 && to >= 0 && to < count
}
