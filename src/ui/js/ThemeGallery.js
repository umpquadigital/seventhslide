.pragma library

// The theme gallery's browsing rules - search, the defaults-only switch and
// the tags narrowed to - shared by the output dialog's gallery and the theme
// picker. Pure functions over the theme maps SessionFacade.themes.list
// returns; each dialog keeps its own state.

/// ``themes`` narrowed, by name (A to Z, any case).
///
/// ``opts``: ``query`` (name or tag substring), ``filterTags`` (the tags a
/// theme must all carry; none, any), ``defaultsOnly`` with ``defaultIds``
/// (the song / Bible defaults), and ``tagsOf(theme)``.
function filterAndSort(themes, opts) {
    const q = String(opts.query || "").trim().toLowerCase()
    const defaults = opts.defaultIds || []
    const wanted = opts.filterTags || []
    const list = (themes || []).filter(function (t) {
        if (opts.defaultsOnly && defaults.indexOf(t.id) < 0)
            return false
        const tags = opts.tagsOf(t)
        return wanted.every(tag => tags.indexOf(tag) >= 0)
                && (String(t.name || "").toLowerCase().indexOf(q) >= 0
                    || tags.some(tag => tag.indexOf(q) >= 0))
    })
    list.sort(function (a, b) {
        let cmp = compare(String(a.name || "").toLowerCase(), String(b.name || "").toLowerCase())
        if (cmp === 0)
            cmp = compare(String(a.id || ""), String(b.id || ""))
        return cmp
    })
    return list
}

function compare(a, b) {
    return a < b ? -1 : (a > b ? 1 : 0)
}

/// Every tag the themes carry, once, sorted, with how many carry it:
/// [{name, count}], as TagFilterMenu lists them.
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
    names.sort()
    return names.map(function (name) { return { name: name, count: counts[name] } })
}
