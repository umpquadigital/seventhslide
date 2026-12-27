import QtQuick
import SeventhSlide

// The Settings dialog's Bibles page: the translations, searching them, and
// renaming, abbreviating, switching off, deleting and importing one. Every
// change persists at once.
QtObject {
    id: state

    required property SessionFacade session
    property string bibleSearchText: ""
    /// The column the list is sorted by, "name" or "abbreviation", and which
    /// way.
    property string bibleSortKey: "name"
    property bool bibleSortAsc: true
    /// The translation picked in the list, or -1. What shows is
    /// ``shownBible``: this one while the search leaves it, else the first.
    property var selectedBibleId: -1
    /// An import is under way: the file is read and written off the window's
    /// thread.
    property bool importing: false

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    signal confirmWanted(string title, string acceptLabel, bool danger, string question, var act)
    /// The operator wants to pick a file to import; pass it to importBible.
    signal importAsked()

    /// Every translation: {id, name, abbreviation, enabled}.
    readonly property var bibles: state.session.bibles.bibles

    /// The translations the search leaves, sorted by ``bibleSortKey``.
    readonly property var bibleRows: {
        const q = state.bibleSearchText
        const key = state.bibleSortKey
        const sign = state.bibleSortAsc ? 1 : -1
        // Ties (no abbreviation) fall back to the name, always A to Z.
        return state.bibles
            .filter(b => SearchText.matches(b.name, q) || SearchText.matches(b.abbreviation, q))
            .sort((a, b) => sign * a[key].localeCompare(b[key]) || a.name.localeCompare(b.name))
    }

    /// The translation whose settings show: the one picked while the search
    /// leaves it, otherwise the first that is left; null when none is.
    readonly property var shownBible: state.bibleRows.find(row => row.id === state.selectedBibleId)
                                      ?? state.bibleRows[0] ?? null

    /// Translation ``id``'s row, whether or not the search leaves it; one
    /// with no words for a translation that is gone.
    function _row(id) {
        return state.bibles.find(b => b.id === id) ?? { name: "", abbreviation: "" }
    }

    /// Sort by column ``key``; by the same one again, the other way.
    function sortBiblesBy(key) {
        if (state.bibleSortKey === key) {
            state.bibleSortAsc = !state.bibleSortAsc
            return
        }
        state.bibleSortKey = key
        state.bibleSortAsc = true
    }

    /// The page opens fresh: no search, the first translation showing.
    function reset() {
        state.bibleSearchText = ""
        state.selectedBibleId = -1
    }

    /// Show translation ``id``'s settings.
    function selectBible(id) {
        if (state.selectedBibleId === id)
            return
        state.selectedBibleId = id
        state.reported("")
    }

    /// Give translation ``id`` the name ``text``, when it is a change.
    function renameBible(id, text) {
        const name = text.trim()
        if (!name.length || name === state._row(id).name)
            return
        state.reported(state.session.bibles.renameBible(id, name))
    }

    /// Give translation ``id`` the abbreviation ``text`` ("" for none), when
    /// it is a change.
    function setAbbreviation(id, text) {
        const abbreviation = text.trim()
        if (abbreviation === state._row(id).abbreviation)
            return
        state.reported(state.session.bibles.setBibleAbbreviation(id, abbreviation))
    }

    /// Offer translation ``id`` for lookup, or not.
    function setEnabled(id, on) {
        state.reported(state.session.bibles.setBibleEnabled(id, on))
    }

    function beginDeleteBible(id) {
        state.selectedBibleId = id
        state.reported("")
        state.confirmWanted(qsTr("Delete translation"), qsTr("Delete"), true,
                            qsTr("Permanently delete the translation “%1”?").arg(state._row(id).name),
                            () => state.performDeleteBible(id))
    }

    function performDeleteBible(id) {
        const err = state.session.bibles.deleteBible(id)
        if (state.selectedBibleId === id)
            state.selectedBibleId = -1
        state.reported(err)
    }

    /// Import the bible file at ``url``, and show it once it is in.
    function importBible(url) {
        if (state.importing)
            return
        state.reported("")
        state.importing = true
        state.session.bibles.importBible(url)
    }

    readonly property Connections _imports: Connections {
        target: state.session.bibles
        function onBibleImported(requestId, result) {
            state.importing = false
            state.reported(result.error ?? "")
            if (!result.error)
                state.selectedBibleId = result.id
        }
    }
}
