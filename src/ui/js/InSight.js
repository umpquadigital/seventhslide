.pragma library

/// Scroll ``flick`` just far enough to show the caret of ``edit``, the text it
/// scrolls.
function caret(edit, flick) {
    const r = edit.cursorRectangle
    if (r.y < flick.contentY)
        flick.contentY = Math.max(0, r.y - edit.topPadding)
    else if (r.y + r.height > flick.contentY + flick.height)
        flick.contentY = Math.min(Math.max(0, flick.contentHeight - flick.height),
                                  r.y + r.height - flick.height + edit.bottomPadding)
}

/// Scroll what is round ``item`` just far enough to show it whole, or its top
/// when it is taller than the view.
function bring(item) {
    for (let at = item.parent; at; at = at.parent) {
        if (at.contentY === undefined || at.contentHeight === undefined)
            continue
        const top = item.mapToItem(at, 0, 0).y
        const below = top + item.height - at.height
        if (top < 0)
            at.contentY += top
        else if (below > 0)
            at.contentY += Math.min(top, below)
    }
}
