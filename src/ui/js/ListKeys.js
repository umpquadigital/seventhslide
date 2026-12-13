.pragma library

// The keys of a list the operator picks rows in (docs/CODING.md, "List
// keys"). Each takes a key event and says whether it is that key.

function plain(event) {
    return (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0
}

/// Return or Enter, Shift allowed (live): what a double-click on the row
/// does.
function isActivate(event) {
    return (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && plain(event)
}

/// Insert (the keypad's too), or Ctrl+Return (Command+Return) where there is
/// no Insert key, as on a Mac's: add to the service.
function isAdd(event) {
    if (event.key === Qt.Key_Insert)
        return plain(event)
    return (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
           && !!(event.modifiers & Qt.ControlModifier)
}

/// Delete, or Ctrl+Backspace (Command+Backspace, the Finder's): delete, after
/// asking.
function isDelete(event) {
    if (event.key === Qt.Key_Delete)
        return plain(event)
    return event.key === Qt.Key_Backspace && !!(event.modifiers & Qt.ControlModifier)
}

/// F2: edit or rename.
function isEdit(event) {
    return event.key === Qt.Key_F2 && event.modifiers === Qt.NoModifier
}

/// Backspace, Alt+Up (Windows Explorer's) or Ctrl+Up (Command+Up, the
/// Finder's): up a folder.
function isUp(event) {
    if (event.key === Qt.Key_Backspace)
        return event.modifiers === Qt.NoModifier
    return event.key === Qt.Key_Up && !!(event.modifiers & (Qt.AltModifier | Qt.ControlModifier))
}
