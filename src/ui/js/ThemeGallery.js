.pragma library

// The tags of the theme gallery, from the theme maps ``show.themes.list``
// returns.

/// Every tag the themes carry, once, in the order they are met, with how many carry it:
/// [{name, count}], as TagFilterMenu takes them.
function tagCatalog(themes) {
    const counts = new Map()
    for (const theme of themes) {
        for (const tag of theme.tags)
            counts.set(tag, (counts.get(tag) || 0) + 1)
    }
    return Array.from(counts, ([name, count]) => ({ name: name, count: count }))
}
