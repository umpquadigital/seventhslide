.pragma library

/// What a screen reader calls a control that has no words of its own: the
/// label of the row ``item`` is in, the nearest item round it with a
/// ``rowLabel`` (FormRow, PickRow, TableRow, the slide editor's SidebarRow).
/// "" for none.
function of(item) {
    for (let at = item.parent; at; at = at.parent) {
        if (at.rowLabel !== undefined)
            return at.rowLabel
    }
    return ""
}
