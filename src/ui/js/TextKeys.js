.pragma library

// The keys that style typed words, in every editor that types them: Ctrl+B,
// Ctrl+I and Ctrl+U (Command on a Mac).

/// The style ``event`` toggles: "bold", "italic" or "underline"; "" for any
/// other key.
function styleFlag(event) {
    if (!(event.modifiers & Qt.ControlModifier))
        return ""
    if (event.key === Qt.Key_B)
        return "bold"
    if (event.key === Qt.Key_I)
        return "italic"
    if (event.key === Qt.Key_U)
        return "underline"
    return ""
}
