.pragma library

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
