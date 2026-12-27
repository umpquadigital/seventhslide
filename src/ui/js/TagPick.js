.pragma library

// The tags a page narrows to, by name, picked from the tags in use ([{name,
// count}], as TagFilterMenu takes them). A tag is the same in any case.

function same(a, b) {
    return a.toLowerCase() === b.toLowerCase()
}

/// Tag ``name`` is one of ``tags``.
function holds(tags, name) {
    return tags.some(tag => same(tag, name))
}

/// ``picked`` without tag ``name``, or with it as ``inUse`` spells it. A tag
/// not in use is not picked: narrowing to it would show nothing.
function toggled(picked, name, inUse) {
    if (holds(picked, name))
        return picked.filter(tag => !same(tag, name))
    const used = inUse.find(tag => same(tag.name, name))
    return used ? picked.concat([used.name]) : picked
}

/// ``picked`` without the tags no longer in use.
function kept(picked, inUse) {
    return picked.filter(name => inUse.some(tag => same(tag.name, name)))
}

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
