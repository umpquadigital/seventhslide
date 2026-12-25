.pragma library

// The tags of the theme gallery, from the theme maps ``show.themes.list``
// returns.

/// Every tag the themes carry, once, in the order they are met, with how many carry it:
/// [{name, count}], as TagFilterMenu takes them.
function tagCatalog(themes, tagsOf) {
    const counts = ({})
    const names = []
    for (let i = 0; i < (themes || []).length; ++i) {
        const tags = tagsOf(themes[i])
        for (let j = 0; j < tags.length; ++j) {
            const t = tags[j]
            if (!t.length)
                continue
            if (counts[t] === undefined) {
                counts[t] = 0
                names.push(t)
            }
            counts[t] += 1
        }
    }
    return names.map(function (name) { return { name: name, count: counts[name] } })
}
