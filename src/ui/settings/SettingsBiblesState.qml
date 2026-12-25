import QtQuick
import SeventhSlide

// The Settings dialog's Bibles page: the translations, searching them, and
// renaming, abbreviating, switching off, deleting and importing one. Every
// change persists at once.
//
// The dialog shows what this asks for: ``reported`` errors, a confirm for
// ``deleteAsked``, and a file chooser for ``importAsked``.
QtObject {
    id: state

    property SessionFacade session
    property string bibleSearchText: ""
    /// The column the list is sorted by, "name" or "abbreviation", and which
    /// way.
    property string bibleSortKey: "name"
    property bool bibleSortAsc: true
    /// The translation picked in the list, or -1. What shows is
    /// ``shownBible``: this one while the search leaves it, else the first.
    property var selectedBibleId: -1
    /// The request of the import under way (``importBible``), or -1: the file
    /// is read and written off the window's thread, and told of once in.
    property real importRequest: -1
    readonly property bool importing: state.importRequest >= 0

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    /// Deleting the open translation needs the operator's word. On yes, call
    /// performDeleteBible(selectedBibleId).
    signal deleteAsked(string message)
    /// The operator wants to pick a file to import; pass it to importBible.
    signal importAsked()

    /// Whether a translation with ``name`` and ``abbreviation`` shows under
    /// the search.
    function bibleMatches(name, abbreviation) {
        const q = state.bibleSearchText
        return SearchText.matches(String(name || ""), q)
               || SearchText.matches(String(abbreviation || ""), q)
    }

    /// Every translation: {id, name, abbreviation, enabled}.
    readonly property var bibles: state.session ? state.session.bibles.bibles : []

    /// The translations the search leaves, sorted by ``bibleSortKey``.
    readonly property var bibleRows: {
        const out = state.bibles.filter(b => state.bibleMatches(b.name, b.abbreviation))
        const key = state.bibleSortKey === "abbreviation" ? "abbreviation" : "name"
        const sign = state.bibleSortAsc ? 1 : -1
        // Ties (no abbreviation) fall back to the name, always A to Z.
        out.sort(function (a, b) {
            return sign * String(a[key]).localeCompare(String(b[key]))
                   || String(a.name).localeCompare(String(b.name))
        })
        return out
    }

    /// The translation whose settings show: the one picked while the search
    /// leaves it, otherwise the first that is left; null when none is.
    readonly property var shownBible: state.bibleRows.find(row => row.id === state.selectedBibleId)
                                      ?? state.bibleRows[0] ?? null

    function bibleName(id) {
        return state.bibles.find(b => b.id === id)?.name ?? ""
    }

    function bibleAbbreviation(id) {
        return state.bibles.find(b => b.id === id)?.abbreviation ?? ""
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
        if (!state.session || id < 0)
            return
        const name = String(text || "").trim()
        if (!name.length || name === state.bibleName(id))
            return
        state.reported(state.session.bibles.renameBible(id, name))
    }

    /// Give translation ``id`` the abbreviation ``text`` ("" for none), when
    /// it is a change.
    function setAbbreviation(id, text) {
        if (!state.session || id < 0)
            return
        const abbreviation = String(text || "").trim()
        if (abbreviation === state.bibleAbbreviation(id))
            return
        state.reported(state.session.bibles.setBibleAbbreviation(id, abbreviation))
    }

    /// Offer translation ``id`` for lookup, or not.
    function setEnabled(id, on) {
        if (!state.session || id < 0)
            return
        state.reported(state.session.bibles.setBibleEnabled(id, on))
    }

    function beginDeleteBible(id) {
        if (id < 0)
            return
        state.selectedBibleId = id
        state.reported("")
        state.deleteAsked(qsTr("Permanently delete the translation “%1”?")
                          .arg(state.bibleName(id)))
    }

    function performDeleteBible(id) {
        if (!state.session || id < 0)
            return
        const err = state.session.bibles.deleteBible(id)
        if (state.selectedBibleId === id)
            state.selectedBibleId = -1
        state.reported(err)
    }

    function openBibleImport() {
        state.importAsked()
    }

    /// Import the bible file at ``url``, and show it once it is in.
    function importBible(url) {
        if (!state.session || state.importing)
            return
        state.reported("")
        state.importRequest = state.session.bibles.importBible(url)
    }

    /// What import ``requestId`` came to: shown, or why not.
    function _bibleImported(requestId, result) {
        if (requestId !== state.importRequest)
            return
        state.importRequest = -1
        if (result && result.error) {
            state.reported(result.error)
            return
        }
        state.reported("")
        if (result && result.id >= 0)
            state.selectedBibleId = result.id
    }

    readonly property Connections _imports: Connections {
        target: state.session ? state.session.bibles : null
        function onBibleImported(requestId, result) {
            state._bibleImported(requestId, result)
        }
    }
}
