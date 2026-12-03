import QtQuick
import SeventhSlide
import "../../js/Reorder.js" as Reorder

// The song editor's view-model: the song being edited (title, lyrics in
// the guided and raw views, play order and arrangements, authors, the
// per-chip theme maps) and every edit to it. SongEditDialog is the sheet
// around it and its panels show it.
//
// What only the view can do is asked for: the verse editor reloads on
// ``verseEditorReloadRequested`` and scrolls on ``verseShown``, and the
// Details page puts the cursor in a new author's name on ``authorAdded`` and
// a new songbook's on ``songbookAdded``.
QtObject {
    id: state

    property SessionFacade session
    /// The show whose outputs the song's themes are picked for, and whose
    /// rundown holds a service item's copy.
    property ShowConsole show
    /// The theme map editor the Lyrics page edits a chip's map in: the
    /// selected theme chip's per-output overrides, { outputId: { text?, bg? } }.
    property ThemeMapEditor themeMapEditor
    readonly property AuthorListModel authorModel: AuthorListModel {}
    readonly property SongbookListModel songbookModel: SongbookListModel {}

    /// The verse editor should reload from ``draftContent``: asked whenever
    /// the draft is loaded from another verse, also one that comes to the
    /// selected place while the index stays the same.
    signal verseEditorReloadRequested()
    /// Verse ``index`` should be scrolled into view.
    signal verseShown(int index)
    /// A chip was added at the end of the play order.
    signal orderChipAdded()
    /// A name is needed for an arrangement, ``mode`` "new" or "rename",
    /// starting from ``initial``; pass it to submitArrangementName.
    signal arrangementNameAsked(string mode, string initial)
    /// Author ``index`` was just added, open and unnamed.
    signal authorAdded(int index)
    /// Songbook ``index`` was just added, open and empty.
    signal songbookAdded(int index)
    /// The operator asked to write the chords out as they are played; on
    /// their yes, call rewriteChordsAsPlayed.
    signal chordRewriteAsked()


    // Details (library songs only): the authors and songbooks are in their
    // models above.
    property string copyrightText: ""
    property string ccliSongNumber: ""
    property string keyText: ""
    /// Semitones the chords are played moved from how they are written, as
    /// a song keeps a move (SongKeys.transposeAmount).
    property int transposeSteps: 0
    /// The fret a capo is on; 0 for none.
    property int capoFret: 0
    /// How the key it is moved into is named, when it has two names: "",
    /// "sharps" or "flats".
    property string playSpelling: ""
    /// For a service item, how the library song is played: ``{transpose,
    /// capo, playSpelling}``; {} when it has none (or for a library song).
    property var libraryPlay: ({})
    property string meterText: ""
    property bool showCopyright: false
    // Topics & Comments (library songs only)
    /// The song's topics, as typed (core tidies them when it saves).
    property var topics: []
    property string commentsText: ""

    property string rawLyrics: ""
    property string rawOrder: ""
    property int selectedOrderIndex: -1
    /// The verse the picked chip plays, or "" when the pick is a title, a
    /// theme change or nothing. Every chip of that verse shows as picked, so
    /// picking a verse shows each place it plays.
    readonly property string selectedOrderVerse: {
        const code = String(state.orderChips[state.selectedOrderIndex] || "").toUpperCase()
        return SongText.isTitleCode(code) || SongText.isThemeCode(code) ? "" : code
    }
    property string titleText: ""
    property bool verseBreakSnapping: false

    property bool open: false
    property bool libraryMode: false
    property var itemId: -1
    /// The show whose rundown holds ``itemId``, as it was when the item
    /// opened: the save goes back there whatever is shown since. Null once
    /// that show closes.
    property ShowConsole itemShow: null
    property var songId: -1
    property string errorText: ""
    /// What Save would have written when the song was opened (``savedForm``).
    property string loadedForm: ""
    property string tab: "lyrics" // lyrics | authors | topics
    property string lyricsMode: "guided" // guided | raw
    property var verses: []          // [{label, content}, ...]
    property var orderChips: []      // ["V1", "C1", ...]
    property int selectedVerse: -1
    onSelectedVerseChanged: state.verseEditorReloadRequested()
    property string draftContent: ""
    // Extra TextEdit topPadding is only for a chord label on the first lyric
    // line. Later lines already get block topMargin from applyVerseEditorSpacing.
    readonly property bool draftFirstLineHasChord: SongText.firstLineHasChord(state.draftContent)
    property bool verseEditorLoading: false
    property int verseEditorEpoch: 0
    readonly property bool hasVerseSelection: state.selectedVerse >= 0
                                              && state.selectedVerse < state.verses.length
    readonly property int selectedTypeIndex: state.hasVerseSelection
        ? SongText.verseTypeIndex(state.verses[state.selectedVerse].label) : 0
    readonly property int selectedVerseNumber: state.hasVerseSelection
        ? SongText.verseNumber(state.verses[state.selectedVerse].label) : 1
    // Drag verse -> reorder list, or drop on the play-order strip
    property int verseDragFrom: -1
    property bool verseDragActive: false
    property bool orderDropHover: false
    property int verseDropInsert: -1
    property string verseDragCode: ""
    // Drag chips within the play-order strip to reorder
    property int chipDragFrom: -1
    property bool chipDragActive: false
    // The chip a drop on the strip lands beside, for a dragged chip or a
    // dragged verse, or -1 when the pointer is over no chip (chipDropSlot).
    property int chipDropHover: -1
    property bool chipDropBefore: false
    property string chipDragCode: ""
    property bool chipDragTitle: false
    property bool chipDragTheme: false
    readonly property bool orderGhostActive: state.verseDragActive || state.chipDragActive
    /// The author picked in the Details table, or -1.
    property int selectedAuthorIndex: -1
    /// The songbook picked in the Details table, or -1.
    property int selectedSongbookIndex: -1
    property var chipMaps: ({})          // { TH1: { outputId: { text?, bg? } } }
    property var arrangements: []        // [{id, name, order, chips}]
    property string activeArrangementId: ""
    property string selectedThemeCode: ""
    /// A theme change was picked in the order (or added) since a verse or the
    /// title was: the Lyrics page's well shows the theme changes and their
    /// themes in place of the verses and their words.
    property bool themeChipOpen: false
    readonly property bool showingThemes: state.themeChipOpen && state.themeChipList.length > 0
    /// Where in the play order the selected theme change was picked: a chip
    /// can play more than once, and what its Previous takes depends on where.
    property int selectedThemeIndex: -1
    /// ``selectedThemeIndex`` while it still holds the selected chip, else the
    /// chip's first place in the play order; -1 when it has none.
    readonly property int selectedThemePlace: state.themeChipPlace(state.selectedThemeCode,
                                                                   state.selectedThemeIndex)
    readonly property var themeChipList: {
        const chips = state.orderChips
        const out = []
        for (let i = 0; i < chips.length; ++i) {
            const c = String(chips[i] || "")
            if (SongText.isThemeCode(c))
                out.push({ code: c.toUpperCase(), orderIndex: i })
        }
        return out
    }
    readonly property string activeArrangementName: {
        for (let i = 0; i < state.arrangements.length; ++i) {
            if (String(state.arrangements[i].id) === state.activeArrangementId)
                return state.arrangementLabel(state.arrangements[i].name)
        }
        return state.arrangementLabel("")
    }
    /// What a theme change's slot takes when it has no theme of its own:
    /// Previous (unset), what the change before it played with, or Above
    /// (SongText.inheritAboveId), the next tier in the theme priority. The
    /// first change has none before it, so its Previous is Above.
    readonly property var themeInheritChoices: [
        { id: "", slotName: qsTr("Previous"), caption: qsTr("Inherit from Previous"),
          icon: "inheritPrevious", previous: true },
        { id: SongText.inheritAboveId, slotName: qsTr("Above"), caption: qsTr("Inherit from Above"),
          icon: "inheritAbove", previous: false }
    ]
    /// What the selected theme change's Previous takes, by output: what the
    /// change before it in the play order played with.
    readonly property var previousThemeMap: SongText.previousThemeMap(
        state.chipMapsAsEdited(), state.orderChips.map(String), state.selectedThemePlace)
    /// The song's key as the editor shows it (SongKeys.describe): whether
    /// the Key field names one, the key it is played in, the shapes a capo
    /// gives. The lyrics are read only while a library song's Key field is
    /// blank, for the key the chords suggest (Details offers it).
    readonly property var keyView: SongKeys.describe(
        state.keyText,
        state.libraryMode && !state.keyText.trim().length ? state.lyricsAsEdited() : "",
        state.transposeSteps, state.capoFret, state.playSpelling)
    /// Over the verses, when the chords are played moved: what they are
    /// written in and what they are played in. "" when they are not moved.
    readonly property string chordsNote: {
        const view = state.keyView
        if (!view.moved)
            return ""
        if (view.readable)
            return qsTr("Chords as written in %1 · played in %2").arg(view.written).arg(view.playing)
        return qsTr("Chords as written · played %1").arg(state.offsetText(view.offset))
    }
    /// Under Play in: how far it is moved from how the chords are written.
    readonly property string playHint: {
        const view = state.keyView
        if (!view.moved)
            return qsTr("As the chords are written")
        const by = state.offsetText(view.offset)
        return view.readable ? qsTr("%1 from %2").arg(by).arg(view.written)
                             : qsTr("%1 from as written").arg(by)
    }
    /// Beside the capo: the shapes it is played with.
    readonly property string capoHint: state.keyView.shapes.length
                                       ? qsTr("Plays %1 shapes").arg(state.keyView.shapes)
                                       : state.capoFret > 0 ? "" : qsTr("No capo")
    /// For a service item: whether this service plays it otherwise than the
    /// library does - in another key, or the key named otherwise, or with
    /// another capo - which ``resetPlayToLibrary`` puts back.
    readonly property bool playDiffers: {
        const lib = state.libraryPlay
        if (state.libraryMode || !lib || lib.transpose === undefined)
            return false
        if (state.capoFret !== Number(lib.capo))
            return true
        const view = state.keyView
        if (view.playing.length) {
            const theirs = SongKeys.describe(state.keyText, "", Number(lib.transpose), 0,
                                             String(lib.playSpelling || ""))
            return theirs.playing !== view.playing
        }
        return SongKeys.transposeAmount(state.transposeSteps - Number(lib.transpose)) !== 0
    }
    readonly property bool hasAuthorSelection: state.selectedAuthorIndex >= 0
                                               && state.selectedAuthorIndex < state.authorModel.count
    readonly property bool hasSongbookSelection: state.selectedSongbookIndex >= 0
                                                 && state.selectedSongbookIndex < state.songbookModel.count
    /// The credits an author can be given, one column each, in column order.
    /// Mirrors ``model::k_author_role_types``; core still validates what is
    /// saved, so this list only decides what can be picked, never what is legal.
    readonly property var authorRoleOptions: [
        { key: "words", label: qsTr("Words") },
        { key: "music", label: qsTr("Music") },
        { key: "translation", label: qsTr("Translation") },
        { key: "arrangement", label: qsTr("Arrangement") },
        { key: "other", label: qsTr("Other") }
    ]

    function verseBreakLabel() {
        return qsTr("Slide break")
    }

    function versePlainPreview(raw) {
        return VerseEditor.plainPreview(String(raw || ""))
    }

    /// Open on the song of rundown item ``id``; it saves to that service only.
    function openItem(id) {
        if (!state.show || id < 0)
            return
        const data = state.show.rundown.songItem(id)
        if (!data || data.itemId === undefined)
            return
        state.libraryMode = false
        state.itemShow = state.show
        state.itemId = data.itemId
        state.songId = -1
        state.loadFields(data.title || "", data.lyrics || "", data.verseOrder || "")
        state.loadThemeMap(data)
        state.clearDetails()
        // Details are the library's, but this service has its own key to
        // play in and capo; the Key field says what they move from.
        state.keyText = data.key ? String(data.key) : ""
        state.loadPlay(data)
        state.libraryPlay = data.libraryPlay || ({})
        state.errorText = ""
        state.tab = "lyrics"
        state.loadedForm = state.savedForm()
        state.open = true
    }

    /// Open on library song ``id``.
    function openLibrary(id) {
        if (!state.session || id < 0)
            return
        const data = state.session.library.getSong(id)
        if (!data || data.songId === undefined)
            return
        state.libraryMode = true
        state.itemShow = null
        state.itemId = -1
        state.songId = data.songId
        state.libraryPlay = ({})
        state.loadFields(data.title || "", data.lyrics || "", data.verseOrder || "")
        state.loadDetails(data)
        state.loadThemeMap(data)
        state.errorText = ""
        state.tab = "lyrics"
        state.loadedForm = state.savedForm()
        state.open = true
    }

    /// Open on a new, empty library song.
    function openNewLibrary() {
        if (!state.session)
            return
        state.libraryMode = true
        state.itemShow = null
        state.itemId = -1
        state.songId = -1
        state.libraryPlay = ({})
        state.loadFields("", "", "")
        state.clearDetails()
        state.loadThemeMap(null)
        state.errorText = ""
        state.tab = "lyrics"
        state.loadedForm = state.savedForm()
        state.open = true
    }

    function loadFields(title, lyrics, order) {
        state.verseEditorLoading = true
        state.verseEditorEpoch += 1
        state.titleText = title
        state.rawLyrics = lyrics
        state.rawOrder = order
        state.selectedVerse = -1
        state.draftContent = ""
        state.lyricsMode = "guided"
        state.syncRawToGuided()
    }

    function clearDetails() {
        state.selectedAuthorIndex = -1
        state.authorModel.clear()
        state.selectedSongbookIndex = -1
        state.songbookModel.clear()
        state.copyrightText = ""
        state.ccliSongNumber = ""
        state.keyText = ""
        state.transposeSteps = 0
        state.capoFret = 0
        state.playSpelling = ""
        state.meterText = ""
        state.showCopyright = false
        state.topics = []
        state.commentsText = ""
    }

    function loadDetails(data) {
        state.selectedAuthorIndex = -1
        state.authorModel.load((data && data.authors) ? data.authors : [])
        state.selectedSongbookIndex = -1
        state.songbookModel.load((data && data.songbooks) ? data.songbooks : [])
        state.copyrightText = (data && data.copyright) ? String(data.copyright) : ""
        state.ccliSongNumber = (data && data.ccliSongNumber) ? String(data.ccliSongNumber) : ""
        state.keyText = (data && data.key) ? String(data.key) : ""
        state.loadPlay(data)
        state.meterText = (data && data.meter) ? String(data.meter) : ""
        state.showCopyright = !!(data && data.showCopyright)
        state.topics = (data && data.topics) ? data.topics.map(String) : []
        state.commentsText = (data && data.comments) ? String(data.comments) : ""
    }

    /// How ``data`` (a song, or a service's copy of one) is played.
    function loadPlay(data) {
        state.transposeSteps = (data && data.transpose) ? Number(data.transpose) : 0
        state.capoFret = (data && data.capo) ? Number(data.capo) : 0
        state.playSpelling = (data && data.playSpelling) ? String(data.playSpelling) : ""
    }

    /// Add topic ``text``, unless the song has it already (in any case): as a
    /// save stores it (SongText.withTopic).
    function addTopic(text) {
        const next = SongText.withTopic(state.topics, String(text || ""))
        if (next.length !== state.topics.length)
            state.topics = next
    }

    function removeTopic(index) {
        if (index < 0 || index >= state.topics.length)
            return
        const next = state.topics.slice()
        next.splice(index, 1)
        state.topics = next
    }

    function loadThemeMap(data) {
        state.themeChipOpen = false
        const pack = (data && data.themeMap) ? data.themeMap : {}
        if (pack.arrangements && pack.arrangements.length) {
            // Each has an id, an order and chips, and active is one of them
            // (theme::SongThemeMap); a name may be empty.
            const arrs = []
            for (let i = 0; i < pack.arrangements.length; ++i) {
                const a = pack.arrangements[i]
                arrs.push({
                    id: String(a.id),
                    name: String(a.name || SongText.defaultArrangementName),
                    order: String(a.order),
                    chips: state.cloneChipMaps(a.chips)
                })
            }
            state.arrangements = arrs
            const active = String(pack.active)
            state.activeArrangementId = active
            const cur = state.findArrangement(active)
            state.chipMaps = cur ? state.cloneChipMaps(cur.chips) : {}
            if (state.orderChips.length === 0 && cur && String(cur.order || "").trim().length) {
                state.rawOrder = String(cur.order)
                state.orderChips = SongText.orderTokens(String(cur.order))
            }
            state.selectedThemeCode = ""
            state.selectedThemeIndex = -1
            state.themeMapEditor.themeMap = {}
            state.ensureThemeChip()
            return
        }
        state.arrangements = [{
            id: "a1",
            name: SongText.defaultArrangementName,
            order: state.orderChips.join(" "),
            chips: {}
        }]
        state.activeArrangementId = "a1"
        state.chipMaps = {}
        state.selectedThemeCode = ""
        state.selectedThemeIndex = -1
        state.themeMapEditor.themeMap = {}
        state.ensureThemeChip()
    }

    function cloneChipMaps(src) {
        const next = {}
        const keys = Object.keys(src || {})
        for (let i = 0; i < keys.length; ++i) {
            const code = String(keys[i] || "").toUpperCase()
            if (!SongText.isThemeCode(code))
                continue
            next[code] = Object.assign({}, src[keys[i]] || {})
        }
        return next
    }

    function findArrangement(id) {
        const want = String(id || "")
        for (let i = 0; i < state.arrangements.length; ++i) {
            if (String(state.arrangements[i].id) === want)
                return state.arrangements[i]
        }
        return null
    }

    function persistActiveArrangement() {
        const id = state.activeArrangementId
        if (!id.length)
            return
        state.flushSelectedChipMap()
        if (state.arrangements.some(a => String(a.id) === id))
            state.arrangements = state.arrangementsAsEdited()
    }

    /// The arrangements with the active one as the editor holds it (its
    /// order and chips), leaving the editor as it is.
    function arrangementsAsEdited() {
        const id = state.activeArrangementId
        if (!id.length)
            return state.arrangements
        const order = state.lyricsMode === "raw"
                    ? String(state.rawOrder || "").trim()
                    : state.orderChips.join(" ")
        return state.arrangements.map(a => String(a.id) !== id ? a : {
            id: a.id,
            name: a.name,
            order: order,
            chips: state.cloneChipMaps(state.chipMapsAsEdited())
        })
    }

    /// The theme map Save stores for the arrangements (SongText.packThemeMap).
    function packedThemeMap() {
        state.persistActiveArrangement()
        return SongText.packThemeMap(state.arrangements, state.activeArrangementId)
    }

    /// An arrangement's name as the editor shows it: the unnamed default reads
    /// "Default" in the operator's language, though it is stored the same in all.
    function arrangementLabel(name) {
        const stored = String(name || "")
        return (!stored.length || stored === SongText.defaultArrangementName) ? qsTr("Default")
                                                                              : stored
    }

    function flushSelectedChipMap() {
        if (SongText.isThemeCode(String(state.selectedThemeCode || "").toUpperCase()))
            state.chipMaps = state.chipMapsAsEdited()
    }

    /// The chip maps with the selected chip's as its editor holds it, leaving
    /// the editor as it is.
    function chipMapsAsEdited() {
        const code = String(state.selectedThemeCode || "").toUpperCase()
        if (!SongText.isThemeCode(code))
            return state.chipMaps
        const maps = Object.assign({}, state.chipMaps)
        maps[code] = Object.assign({}, state.themeMapEditor.themeMap || {})
        return maps
    }

    /// Select theme chip ``code``, the one at ``orderIndex`` in the play order
    /// when given, and load its map into the editor.
    function syncThemeMapFromChip(code, orderIndex) {
        const id = String(code || "").toUpperCase()
        state.selectedThemeCode = SongText.isThemeCode(id) ? id : ""
        if (orderIndex !== undefined)
            state.selectedThemeIndex = orderIndex
        if (!state.selectedThemeCode.length) {
            state.themeMapEditor.themeMap = {}
            return
        }
        state.themeMapEditor.themeMap = Object.assign({}, (state.chipMaps && state.chipMaps[id]) || {})
    }

    /// ``orderIndex`` when the play order has theme chip ``code`` there, else
    /// the chip's first place in it; -1 when it has none.
    function themeChipPlace(code, orderIndex) {
        const want = String(code || "").toUpperCase()
        if (!want.length)
            return -1
        const at = function (i) { return String(state.orderChips[i] || "").toUpperCase() === want }
        if (orderIndex >= 0 && orderIndex < state.orderChips.length && at(orderIndex))
            return orderIndex
        for (let i = 0; i < state.orderChips.length; ++i) {
            if (at(i))
                return i
        }
        return -1
    }

    function themeChipCodes() {
        const out = []
        for (let i = 0; i < state.orderChips.length; ++i) {
            const c = String(state.orderChips[i] || "").toUpperCase()
            if (SongText.isThemeCode(c))
                out.push(c)
        }
        return out
    }

    /// Keep a theme change loaded in the map editor while the order has one:
    /// the one picked if it is still there, else the first. Nothing otherwise.
    function ensureThemeChip() {
        const codes = state.themeChipCodes()
        if (!codes.length) {
            state.selectedThemeCode = ""
            state.selectedThemeIndex = -1
            state.themeMapEditor.themeMap = {}
            return
        }
        const cur = String(state.selectedThemeCode || "").toUpperCase()
        state.syncThemeMapFromChip(codes.indexOf(cur) >= 0 ? cur : codes[0])
    }

    /// After the order changed under the pick: while the well shows the
    /// theme changes, the order's pick is the picked change, so the strip and
    /// the well agree; with no change left, the well shows the verses again.
    function followThemePick() {
        if (!state.themeChipOpen)
            return
        if (state.selectedThemePlace >= 0)
            state.selectedOrderIndex = state.selectedThemePlace
        else
            state.themeChipOpen = false
    }

    /// Credit author ``index`` with ``type`` (``words``, ``music``, ...), or
    /// take the credit away: credits are a set, so one person can be words
    /// *and* arrangement. The author is picked too.
    function toggleAuthorRole(index, type) {
        if (index < 0 || index >= state.authorModel.count)
            return
        // Picking it can let go of an unnamed author above it, which goes:
        // the credit is for the row picked, wherever it now is.
        state.selectAuthor(index)
        state.authorModel.toggleCredit(state.selectedAuthorIndex, String(type))
    }

    /// Whether author ``credits`` (as the model holds them) include ``type``.
    function hasRole(credits, type) {
        return (credits || []).some(function (c) { return c.type === type })
    }

    /// Pick author ``index`` (letting go of the one picked before). One let
    /// go of above it, unnamed, goes, and the rows below move up one.
    function selectAuthor(index) {
        if (index < 0 || index >= state.authorModel.count)
            return
        if (index !== state.selectedAuthorIndex) {
            const before = state.authorModel.count
            const closing = state.selectedAuthorIndex
            state.closeAuthor()
            if (state.authorModel.count < before && closing < index)
                index -= 1
        }
        state.selectedAuthorIndex = index
    }

    /// Let go of the author picked. One added and left without a name goes.
    function closeAuthor() {
        const index = state.selectedAuthorIndex
        state.selectedAuthorIndex = -1
        if (index >= 0 && index < state.authorModel.count
                && !state.authorModel.nameAt(index).trim().length)
            state.removeAuthor(index)
    }

    /// Name author ``index`` ``value``; an empty name leaves the old one.
    function renameAuthor(index, value) {
        const name = String(value || "").trim()
        if (name.length)
            state.setAuthorAt(index, name)
    }

    /// Author ``index``'s name edit ended with ``value``: it is the name when
    /// it has one, and an author still without a name (one just added) goes.
    function finishAuthorName(index, value) {
        if (index < 0 || index >= state.authorModel.count)
            return
        state.renameAuthor(index, value)
        if (!state.authorModel.nameAt(index).trim().length)
            state.removeAuthor(index)
    }

    function detailMeta() {
        return Object.assign(state.detailFields(), { themeMap: state.packedThemeMap() })
    }

    /// Details as Save keeps them, the theme map aside.
    function detailFields() {
        return {
            authors: state.authorModel.authors(),
            songbooks: state.songbookModel.songbooks(),
            copyright: state.copyrightText,
            ccliSongNumber: state.ccliSongNumber,
            key: state.keyText,
            transpose: state.transposeSteps,
            capo: state.capoFret,
            playSpelling: state.playSpelling,
            meter: state.meterText,
            showCopyright: state.showCopyright,
            topics: state.topics,
            comments: state.commentsText
        }
    }

    /// How it is played, as Save keeps it (a service item's own).
    function playFields() {
        return {
            transpose: state.transposeSteps,
            capo: state.capoFret,
            playSpelling: state.playSpelling
        }
    }

    /// A service item: play it as the library song is played.
    function resetPlayToLibrary() {
        if (state.libraryPlay.transpose === undefined)
            return
        state.loadPlay(state.libraryPlay)
    }

    /// A move of ``n`` semitones as words: "+2", "−3", "0".
    function offsetText(n) {
        return n > 0 ? "+" + n : n < 0 ? "\u2212" + (-n) : "0"
    }

    /// Play the chords ``delta`` semitones higher (lower when negative).
    /// Back where the chords are written, there is no key moved into to
    /// name, so the choice of name goes.
    function stepTranspose(delta) {
        state.transposeSteps = SongKeys.transposeAmount(state.transposeSteps + delta)
        if (state.transposeSteps === 0)
            state.playSpelling = ""
    }

    /// Play the chords as they are written.
    function resetTranspose() {
        state.transposeSteps = 0
        state.playSpelling = ""
    }

    /// Take the key the chords suggest for the blank Key field.
    function useSuggestedKey() {
        if (state.keyView.suggested.length)
            state.keyText = state.keyView.suggested
    }

    /// Ask to write the chords out as they are played (chordRewriteAsked).
    function askChordRewrite() {
        if (state.keyView.moved)
            state.chordRewriteAsked()
    }

    /// Write every chord as it is played now, set the Key field to the key
    /// it is played in (when it names one), and play it as written. An edit
    /// like any other: Cancel still leaves the song as it was.
    function rewriteChordsAsPlayed() {
        const view = state.keyView
        if (!view.moved)
            return
        const guided = state.lyricsMode === "guided"
        const at = state.selectedVerse
        if (guided)
            state.syncGuidedToRaw()
        state.rawLyrics = SongKeys.lyricsAsPlayed(state.keyText, state.rawLyrics,
                                                  state.transposeSteps, state.playSpelling)
        if (view.readable)
            state.keyText = view.playingText
        state.resetTranspose()
        if (guided) {
            state.syncRawToGuided()
            state.selectVerse(at)
        }
    }

    /// The lyrics as they stand, the verse being typed into among them.
    function lyricsAsEdited() {
        return state.lyricsMode === "guided" ? SongText.lyrics(state.versesWithDraft())
                                             : state.rawLyrics
    }

    function setAuthorAt(index, value) {
        if (index < 0 || index >= state.authorModel.count)
            return
        state.authorModel.setName(index, value)
    }

    /// A new, unnamed author, open for its name.
    function addAuthor() {
        state.closeAuthor()
        state.authorModel.append("")
        state.selectedAuthorIndex = state.authorModel.count - 1
        state.authorAdded(state.selectedAuthorIndex)
    }

    function removeAuthor(index) {
        if (index < 0 || index >= state.authorModel.count)
            return
        state.authorModel.remove(index)
        if (state.selectedAuthorIndex === index)
            state.selectedAuthorIndex = -1
        else if (state.selectedAuthorIndex > index)
            state.selectedAuthorIndex -= 1
    }

    /// Whether the picked author can move ``delta`` places (-1 up, 1 down).
    function canMoveAuthor(delta) {
        const to = state.selectedAuthorIndex + delta
        return state.hasAuthorSelection && to >= 0 && to < state.authorModel.count
    }

    /// Move the picked author ``delta`` places: the order the song credits
    /// its authors in.
    function moveAuthor(delta) {
        if (!state.canMoveAuthor(delta))
            return
        const from = state.selectedAuthorIndex
        state.authorModel.move(from, from + delta)
        state.selectedAuthorIndex = from + delta
    }

    /// Pick songbook ``index`` (letting go of the one picked before). One
    /// let go of above it, empty, goes, and the rows below move up one.
    function selectSongbook(index) {
        if (index < 0 || index >= state.songbookModel.count)
            return
        if (index !== state.selectedSongbookIndex) {
            const before = state.songbookModel.count
            const closing = state.selectedSongbookIndex
            state.closeSongbook()
            if (state.songbookModel.count < before && closing < index)
                index -= 1
        }
        state.selectedSongbookIndex = index
    }

    /// Let go of the songbook picked. One added and left empty goes.
    function closeSongbook() {
        const index = state.selectedSongbookIndex
        state.selectedSongbookIndex = -1
        if (state.songbookModel.isEmptyAt(index))
            state.removeSongbook(index)
    }

    /// A new, empty songbook, open for its name.
    function addSongbook() {
        state.closeSongbook()
        state.songbookModel.append()
        state.selectedSongbookIndex = state.songbookModel.count - 1
        state.songbookAdded(state.selectedSongbookIndex)
    }

    function removeSongbook(index) {
        if (index < 0 || index >= state.songbookModel.count)
            return
        state.songbookModel.remove(index)
        if (state.selectedSongbookIndex === index)
            state.selectedSongbookIndex = -1
        else if (state.selectedSongbookIndex > index)
            state.selectedSongbookIndex -= 1
    }

    /// Set ``field`` (``name``, ``entry`` or ``tune``) of songbook ``index``.
    function setSongbookField(index, field, value) {
        state.songbookModel.setField(index, field, String(value || ""))
    }

    /// Songbook ``index``'s ``field`` edit ended with ``value``: kept, and a
    /// songbook still with nothing in it (one just added) goes.
    function finishSongbookField(index, field, value) {
        state.setSongbookField(index, field, value)
        if (state.songbookModel.isEmptyAt(index))
            state.removeSongbook(index)
    }

    /// Back to closed, with nothing half-done.
    function close() {
        state.selectedAuthorIndex = -1
        state.selectedSongbookIndex = -1
        state.cancelVerseOrderDrag()
        state.cancelChipOrderDrag()
        state.open = false
        state.errorText = ""
        state.selectedVerse = -1
    }

    function syncGuidedToRaw() {
        state.commitDraft()
        state.rawLyrics = SongText.lyrics(state.verses)
        state.rawOrder = state.orderChips.join(" ")
    }

    function syncRawToGuided() {
        state.selectedVerse = -1
        state.draftContent = ""
        state.verses = SongText.verses(state.rawLyrics)
        const orderText = String(state.rawOrder || "").trim()
        state.orderChips = SongText.orderTokens(orderText)
        if (state.verses.length > 0)
            state.selectVerse(0)
        state.verseEditorReloadRequested()
    }

    function setLyricsMode(mode) {
        if (state.lyricsMode === mode)
            return
        if (state.lyricsMode === "guided" && mode === "raw")
            state.syncGuidedToRaw()
        else if (state.lyricsMode === "raw" && mode === "guided")
            state.syncRawToGuided()
        state.lyricsMode = mode
        if (mode === "guided")
            state.verseEditorReloadRequested()
    }

    function remapOrderCodes(fromCode, toCode, swap) {
        const a = String(fromCode || "").toUpperCase()
        const b = String(toCode || "").toUpperCase()
        if (!a.length || a === b)
            return
        const next = state.orderChips.slice()
        for (let i = 0; i < next.length; ++i) {
            const c = String(next[i] || "").toUpperCase()
            if (c === a)
                next[i] = b
            else if (swap && c === b)
                next[i] = a
        }
        state.orderChips = next
    }

    function applyVerseIdentity(index, typeName, number) {
        if (index < 0 || index >= state.verses.length)
            return
        const canonType = SongText.verseTypeName(typeName)
        let n = Math.max(1, Math.min(99, Number(number)))
        state.commitDraft()
        const oldLabel = state.verses[index].label
        const oldType = SongText.verseTypeName(oldLabel)
        const oldNumber = SongText.verseNumber(oldLabel)
        const oldCode = state.verseCodeAt(index)
        const other = SongText.findVerse(state.verses, canonType, n, index)
        const next = state.verses.slice()
        if (other >= 0 && String(oldType).toLowerCase() === String(canonType).toLowerCase()) {
            const newLabel = SongText.makeVerseLabel(canonType, n)
            const otherLabel = SongText.makeVerseLabel(oldType, oldNumber)
            next[index] = { label: newLabel, content: next[index].content }
            next[other] = { label: otherLabel, content: next[other].content }
            state.verses = next
            state.remapOrderCodes(oldCode, SongText.baseVerseCode(SongText.labelToCode(newLabel)).toUpperCase(), true)
            if (state.selectedVerse === index)
                state.draftContent = next[index].content || ""
            else if (state.selectedVerse === other)
                state.draftContent = next[other].content || ""
            return
        }
        if (other >= 0)
            n = SongText.nextFreeVerseNumber(state.verses, canonType, n, index)
        if (n < 0) {
            state.errorText = qsTr("Every %1 number up to 99 is taken.").arg(canonType)
            return
        }
        const newLabel = SongText.makeVerseLabel(canonType, n)
        if (String(newLabel).toLowerCase() === String(oldLabel || "").toLowerCase())
            return
        next[index] = { label: newLabel, content: next[index].content }
        state.verses = next
        state.remapOrderCodes(oldCode, SongText.baseVerseCode(SongText.labelToCode(newLabel)).toUpperCase(), false)
        if (state.selectedVerse === index)
            state.draftContent = next[index].content || ""
    }

    function setSelectedVerseType(typeIndex) {
        if (!state.hasVerseSelection)
            return
        const typeName = SongText.verseTypes[typeIndex]
        state.applyVerseIdentity(state.selectedVerse, typeName, state.selectedVerseNumber)
    }

    function setSelectedVerseNumber(number) {
        if (!state.hasVerseSelection)
            return
        state.applyVerseIdentity(state.selectedVerse, SongText.verseTypeName(
                                    state.verses[state.selectedVerse].label), number)
    }

    function chipLabel(code) {
        if (SongText.isThemeCode(code))
            return qsTr("Th")
        if (SongText.isTitleCode(code))
            return qsTr("Ti")
        return String(code || "")
    }

    function nextThemeChipCode() {
        return SongText.nextThemeCode(state.orderChips.map(String))
    }

    function nextArrangementId() {
        const taken = {}
        for (let i = 0; i < state.arrangements.length; ++i)
            taken[String(state.arrangements[i].id)] = true
        let n = 1
        while (taken["a" + n])
            n += 1
        return "a" + n
    }

    /// Add ``code`` at the end of the order and pick it there: a change
    /// added shows the theme changes (addThemeChip), anything else the verses.
    function insertOrderChip(code) {
        const next = state.orderChips.slice()
        next.push(code)
        state.orderChips = next
        state.selectedOrderIndex = next.length - 1
        state.themeChipOpen = false
        state.orderChipAdded()
    }

    /// Pick chip ``index`` in the order: a theme change shows the theme
    /// changes in the well with it picked, a verse the verses with it picked.
    function selectOrderChip(index) {
        if (index < 0 || index >= state.orderChips.length)
            return
        const code = String(state.orderChips[index] || "")
        state.selectedOrderIndex = index
        if (SongText.isThemeCode(code)) {
            state.flushSelectedChipMap()
            state.syncThemeMapFromChip(code, index)
            state.themeChipOpen = true
            return
        }
        state.themeChipOpen = false
        if (SongText.isTitleCode(code))
            return
        const vi = state.findVerseIndexByCode(code)
        if (vi >= 0)
            state.selectVerse(vi)
        state.selectedOrderIndex = index
    }

    function findVerseIndexByCode(code) {
        const want = String(code || "").toUpperCase()
        for (let i = 0; i < state.verses.length; ++i) {
            if (state.verseCodeAt(i) === want)
                return i
        }
        return -1
    }

    function commitDraft() {
        if (state.verseEditorLoading)
            return
        if (state.selectedVerse < 0 || state.selectedVerse >= state.verses.length)
            return
        state.verses = state.versesWithDraft()
    }

    function selectVerse(index) {
        if (index < 0 || index >= state.verses.length) {
            state.commitDraft()
            state.selectedVerse = -1
            state.draftContent = ""
            return
        }
        const nextContent = (state.verses[index] && state.verses[index].content) || ""
        if (state.selectedVerse === index) {
            if (nextContent === state.draftContent)
                return
            state.draftContent = nextContent
            state.verseEditorReloadRequested()
            return
        }
        state.commitDraft()
        state.selectedVerse = index
        state.draftContent = nextContent
        state.pickVerseInOrder(index)
    }

    /// Move the order's pick to verse ``index``'s first chip, which marks
    /// every place it plays, or to nothing when it is not in the order.
    function pickVerseInOrder(index) {
        state.selectedOrderIndex = state.orderChips.map(function (c) {
            return String(c || "").toUpperCase()
        }).indexOf(state.verseCodeAt(index))
    }

    /// Add verse `index` to the order before chip `at`, or at the end when
    /// `at` is left out or -1.
    function addToVerseOrder(index, at) {
        if (index < 0 || index >= state.verses.length)
            return
        const code = state.verseCodeAt(index)
        const next = state.orderChips.slice()
        const pos = at === undefined || at < 0 || at > next.length ? next.length : at
        next.splice(pos, 0, code)
        state.orderChips = next
        if (state.selectedOrderIndex >= pos)
            state.selectedOrderIndex += 1
        if (state.selectedThemeIndex >= pos)
            state.selectedThemeIndex += 1
    }

    function verseCodeAt(index) {
        if (index < 0 || index >= state.verses.length)
            return ""
        return SongText.baseVerseCode(SongText.labelToCode(state.verses[index].label)).toUpperCase()
    }

    function beginVerseOrderDrag(index) {
        if (index < 0 || index >= state.verses.length)
            return
        state.cancelChipOrderDrag()
        state.verseDragFrom = index
        state.verseDragCode = state.verseCodeAt(index)
        state.verseDragActive = true
        state.orderDropHover = false
        state.verseDropInsert = -1
    }

    function finishVerseOrderDrag() {
        if (!state.verseDragActive)
            return
        const from = state.verseDragFrom
        const dropOrder = state.orderDropHover
        const insertAt = state.verseDropInsert
        const orderAt = state.chipDropSlot()
        state.cancelVerseOrderDrag()
        if (dropOrder && from >= 0) {
            state.addToVerseOrder(from, orderAt)
            return
        }
        if (insertAt >= 0 && from >= 0)
            state.moveVerse(from, insertAt)
    }

    function cancelVerseOrderDrag() {
        state.verseDragActive = false
        state.verseDragFrom = -1
        state.verseDragCode = ""
        state.orderDropHover = false
        state.verseDropInsert = -1
        state.chipDropHover = -1
        state.chipDropBefore = false
    }

    /// The place in the order a drop on the strip lands, as the index it is
    /// put before, or -1 when it is over no chip: a verse then goes at the
    /// end, and a chip stays where it is.
    function chipDropSlot() {
        if (state.chipDropHover < 0)
            return -1
        return state.chipDropBefore ? state.chipDropHover : state.chipDropHover + 1
    }

    /// Move chip ``from`` to slot ``insertBefore``. What is picked in the
    /// order, and the theme change picked, move with their chips.
    function moveOrderChip(from, insertBefore) {
        const to = Reorder.landing(from, insertBefore, state.orderChips.length)
        if (to < 0)
            return
        state.orderChips = Reorder.moved(state.orderChips, from, to)
        if (state.selectedOrderIndex >= 0)
            state.selectedOrderIndex = Reorder.indexAfterMove(state.selectedOrderIndex, from, to)
        if (state.selectedThemeIndex >= 0)
            state.selectedThemeIndex = Reorder.indexAfterMove(state.selectedThemeIndex, from, to)
    }

    function beginChipOrderDrag(index) {
        if (index < 0 || index >= state.orderChips.length)
            return
        state.cancelVerseOrderDrag()
        const code = String(state.orderChips[index] || "")
        state.chipDragFrom = index
        state.chipDragCode = code
        state.chipDragTitle = SongText.isTitleCode(code)
        state.chipDragTheme = SongText.isThemeCode(code)
        state.chipDragActive = true
        state.chipDropHover = -1
        state.chipDropBefore = false
    }

    function finishChipOrderDrag() {
        if (!state.chipDragActive)
            return
        const from = state.chipDragFrom
        const insertAt = state.chipDropSlot()
        state.cancelChipOrderDrag()
        if (insertAt >= 0)
            state.moveOrderChip(from, insertAt)
    }

    function cancelChipOrderDrag() {
        state.chipDragActive = false
        state.chipDragFrom = -1
        state.chipDragCode = ""
        state.chipDragTitle = false
        state.chipDragTheme = false
        state.chipDropHover = -1
        state.chipDropBefore = false
    }

    function addTitleChip() {
        state.insertOrderChip("T1")
    }

    function addThemeChip() {
        const code = state.nextThemeChipCode()
        const maps = Object.assign({}, state.chipMaps)
        maps[code] = {}
        state.chipMaps = maps
        state.insertOrderChip(code)
        state.flushSelectedChipMap()
        state.syncThemeMapFromChip(code, state.orderChips.length - 1)
        state.themeChipOpen = true
    }

    function removeOrderChip(index) {
        if (index < 0 || index >= state.orderChips.length)
            return
        const code = String(state.orderChips[index] || "").toUpperCase()
        const next = state.orderChips.slice()
        next.splice(index, 1)
        state.orderChips = next
        if (state.selectedOrderIndex === index)
            state.selectedOrderIndex = Math.min(index, next.length - 1)
        else if (state.selectedOrderIndex > index)
            state.selectedOrderIndex -= 1
        if (state.selectedThemeIndex > index)
            state.selectedThemeIndex -= 1
        if (SongText.isThemeCode(code)) {
            // Its picks go with its last place in the order: a chip that
            // still plays elsewhere keeps them.
            const stillPlays = next.some(function (c) { return String(c || "").toUpperCase() === code })
            if (!stillPlays) {
                const maps = Object.assign({}, state.chipMaps)
                delete maps[code]
                state.chipMaps = maps
            }
            if (String(state.selectedThemeCode || "").toUpperCase() === code)
                state.ensureThemeChip()
        }
        state.followThemePick()
    }

    function selectArrangement(id) {
        const want = String(id || "")
        if (!want.length || want === state.activeArrangementId)
            return
        if (!state.findArrangement(want))
            return
        state.persistActiveArrangement()
        state.activeArrangementId = want
        const a = state.findArrangement(want)
        const orderText = String((a && a.order) || "").trim()
        state.orderChips = SongText.orderTokens(orderText)
        state.rawOrder = state.orderChips.join(" ")
        state.chipMaps = state.cloneChipMaps((a && a.chips) || {})
        state.selectedOrderIndex = state.orderChips.length ? 0 : -1
        state.selectedThemeCode = ""
        state.selectedThemeIndex = -1
        state.themeMapEditor.themeMap = {}
        state.ensureThemeChip()
        state.followThemePick()
    }

    function beginNewArrangement() {
        state.arrangementNameAsked("new", qsTr("Arrangement %1").arg(state.arrangements.length + 1))
    }

    function beginRenameArrangement() {
        state.arrangementNameAsked("rename", state.activeArrangementName)
    }

    /// Name a new arrangement (``mode`` "new") or the one shown ("rename").
    function submitArrangementName(mode: string, typed: string) {
        const name = typed.trim()
        if (!name.length)
            return
        if (mode === "new") {
            state.persistActiveArrangement()
            const id = state.nextArrangementId()
            const next = state.arrangements.slice()
            next.push({
                id: id,
                name: name,
                order: state.orderChips.join(" "),
                chips: state.cloneChipMaps(state.chipMaps)
            })
            state.arrangements = next
            state.activeArrangementId = id
            return
        }
        const arrs = state.arrangements.slice()
        for (let i = 0; i < arrs.length; ++i) {
            if (String(arrs[i].id) !== state.activeArrangementId)
                continue
            arrs[i] = {
                id: arrs[i].id,
                // The draft starts as the shown name: unchanged, keep what is stored.
                name: name === state.arrangementLabel(arrs[i].name) ? arrs[i].name : name,
                order: arrs[i].order,
                chips: arrs[i].chips
            }
            state.arrangements = arrs
            return
        }
    }

    function duplicateArrangement() {
        state.persistActiveArrangement()
        const src = state.findArrangement(state.activeArrangementId)
        if (!src)
            return
        const id = state.nextArrangementId()
        const next = state.arrangements.slice()
        next.push({
            id: id,
            name: qsTr("%1 copy").arg(state.arrangementLabel(src.name)),
            order: state.orderChips.join(" "),
            chips: state.cloneChipMaps(state.chipMaps)
        })
        state.arrangements = next
        state.activeArrangementId = id
    }

    function deleteArrangement() {
        if (state.arrangements.length < 2)
            return
        const id = state.activeArrangementId
        const next = []
        for (let i = 0; i < state.arrangements.length; ++i) {
            if (String(state.arrangements[i].id) !== id)
                next.push(state.arrangements[i])
        }
        if (!next.length)
            return
        state.arrangements = next
        state.activeArrangementId = String(next[0].id)
        const a = next[0]
        const orderText = String(a.order || "").trim()
        state.orderChips = SongText.orderTokens(orderText)
        state.rawOrder = state.orderChips.join(" ")
        state.chipMaps = state.cloneChipMaps(a.chips || {})
        state.selectedOrderIndex = state.orderChips.length ? 0 : -1
        state.selectedThemeCode = ""
        state.selectedThemeIndex = -1
        state.themeMapEditor.themeMap = {}
        state.ensureThemeChip()
        state.followThemePick()
    }

    function addVerse() {
        state.commitDraft()
        const n = SongText.nextFreeVerseNumber(state.verses, "Verse", 1, -1)
        if (n < 0) {
            state.errorText = qsTr("Every %1 number up to 99 is taken.").arg("Verse")
            return
        }
        const label = SongText.makeVerseLabel("Verse", n)
        state.verses = state.verses.concat([{ label: label, content: "" }])
        state.selectedVerse = state.verses.length - 1
        state.draftContent = ""
        state.pickVerseInOrder(state.selectedVerse)
        state.verseShown(state.selectedVerse)
    }

    function removeSelectedVerse() {
        state.removeVerse(state.selectedVerse)
    }

    /// A copy of the selected verse after it, as the next free number of its
    /// type, and select the copy.
    function duplicateSelectedVerse() {
        if (!state.hasVerseSelection)
            return
        state.commitDraft()
        const from = state.selectedVerse
        const type = SongText.verseTypeName(state.verses[from].label)
        const n = SongText.nextFreeVerseNumber(state.verses, type, 1, -1)
        if (n < 0) {
            state.errorText = qsTr("Every %1 number up to 99 is taken.").arg(type)
            return
        }
        const copy = { label: SongText.makeVerseLabel(type, n), content: state.verses[from].content }
        const next = state.verses.slice()
        next.splice(from + 1, 0, copy)
        state.verses = next
        state.selectedVerse = from + 1
        state.draftContent = copy.content || ""
        state.pickVerseInOrder(state.selectedVerse)
        state.verseShown(state.selectedVerse)
    }

    /// The numbers other verses of type ``typeName`` use, in order, for the
    /// verse picker to show beside its number field.
    function verseNumbersInUse(typeName) {
        const type = SongText.verseTypeName(typeName).toLowerCase()
        const out = []
        for (let i = 0; i < state.verses.length; ++i) {
            if (i === state.selectedVerse)
                continue
            if (SongText.verseTypeName(state.verses[i].label).toLowerCase() === type)
                out.push(SongText.verseNumber(state.verses[i].label))
        }
        return out.sort(function (a, b) { return a - b })
    }

    function removeVerse(index) {
        if (index < 0 || index >= state.verses.length)
            return
        state.commitDraft()
        const wasSelected = state.selectedVerse === index
        const next = state.verses.slice()
        next.splice(index, 1)
        state.verses = next
        if (next.length === 0) {
            state.selectedVerse = -1
            state.draftContent = ""
        } else if (state.selectedVerse >= next.length) {
            state.selectedVerse = next.length - 1
            state.draftContent = next[state.selectedVerse].content || ""
        } else if (state.selectedVerse === index) {
            state.draftContent = next[state.selectedVerse].content || ""
        } else if (state.selectedVerse > index) {
            state.selectedVerse -= 1
        }
        if (wasSelected) {
            state.verseEditorReloadRequested()
            state.pickVerseInOrder(state.selectedVerse)
        }
    }

    function moveVerse(from, insertBefore) {
        const to = Reorder.landing(from, insertBefore, state.verses.length)
        if (to < 0)
            return
        state.commitDraft()
        const item = state.verses[from]
        const wasSelected = state.selectedVerse === from
        state.verses = Reorder.moved(state.verses, from, to)
        state.selectedVerse = to
        state.draftContent = item.content || ""
        state.verseEditorReloadRequested()
        // The moved verse is picked, in the order too, as a click picks it.
        if (!wasSelected)
            state.pickVerseInOrder(to)
    }

    /// The verses with the one being typed into as it stands (what
    /// ``commitDraft`` keeps), leaving the editor as it is.
    function versesWithDraft() {
        if (state.verseEditorLoading || state.selectedVerse < 0
                || state.selectedVerse >= state.verses.length)
            return state.verses
        const next = state.verses.slice()
        next[state.selectedVerse] = { label: next[state.selectedVerse].label,
                                      content: state.draftContent }
        return next
    }

    /// What Save would write, as one string; it changes nothing.
    function savedForm() {
        const lyrics = state.lyricsAsEdited()
        const order = state.lyricsMode === "guided" ? state.orderChips.join(" ") : state.rawOrder
        const themes = SongText.packThemeMap(state.arrangementsAsEdited(), state.activeArrangementId)
        const rest = state.libraryMode ? Object.assign(state.detailFields(), { themeMap: themes })
                                       : { themeMap: themes, play: state.playFields() }
        return JSON.stringify([state.titleText, lyrics, order, rest])
    }

    /// Whether closing now would lose anything.
    function hasChanges() {
        return state.open && state.savedForm() !== state.loadedForm
    }

    /// Write the song back; false (with ``errorText`` set) when it was
    /// refused.
    function save() {
        if (!state.session)
            return false
        if (state.lyricsMode === "guided")
            state.syncGuidedToRaw()
        if (state.libraryMode) {
            const meta = state.detailMeta()
            if (state.songId >= 0) {
                const err = state.session.library.updateSong(
                            state.songId, state.titleText, state.rawLyrics, state.rawOrder, meta)
                if (err.length) {
                    state.errorText = err
                    return false
                }
            } else {
                const result = state.session.library.createSong(
                            state.titleText, state.rawLyrics, state.rawOrder, meta)
                if (result && result.error) {
                    state.errorText = result.error
                    return false
                }
            }
            return true
        }
        if (!state.itemShow) {
            state.errorText = qsTr("The rundown this song came from has closed.")
            return false
        }
        const err = state.itemShow.rundown.updateSongItem(
                    state.itemId, state.titleText, state.rawLyrics, state.rawOrder,
                    state.packedThemeMap(), state.playFields())
        if (err.length) {
            state.errorText = err
            return false
        }
        return true
    }
}
