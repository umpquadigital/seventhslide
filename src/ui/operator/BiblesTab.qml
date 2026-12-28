pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// The library's Bibles tab: a translation picker in the toolbar, a reference
// typed into the search field (resolved live, with book-name suggestions) and
// the chapter's verses, selected with the usual list rules and dragged (or
// added) onto the service.
LibraryTab {
    id: tab

    /// The search field, for the suggestions to drop down from.
    property Item searchAnchor: null

    searchPlaceholder: qsTr("Search a reference…")
    onSearchChanged: {
        if (tab.current) {
            tab.liveSearch()
            tab.refreshSuggestions()
        }
    }
    toolbarExtra: translationPicker

    addableSelectionCount: tab.selectedVerses.length
    offersConvert: true
    canConvert: tab.addItemCount === 1 && tab.session.bibles.selectedBibleId >= 0
    exportChoices: [{ id: "images", label: qsTr("As images…"), icon: "image" }]
    canExport: tab.addItemCount > 0 && tab.session.bibles.selectedBibleId >= 0

    /// The Bibles switched on: the ones offered.
    readonly property var enabledBibles: tab.session.bibles.bibles.filter(b => b.enabled)

    /// What the search field's reference resolves to (``resolveBibleRef``), or null.
    property var resolved: null

    marqueeSelection: tab.verseSelection

    /// The selected verses of the current chapter (by verse number, in
    /// reading order; may be non-contiguous).
    readonly property ListSelection verseSelection: ListSelection {
        model: tab.session.bibles.bibleVerses
        keyRole: BibleVerseListModel.VerseNumRole
        rowOrder: true
        view: verseList
    }
    readonly property var selectedVerses: tab.verseSelection.keys
    /// The runs of consecutive verses selected, as ``{verseStart, verseEnd}``.
    readonly property var verseRuns: {
        const runs = []
        for (const verse of tab.selectedVerses) {
            const last = runs[runs.length - 1]
            if (last?.verseEnd === verse - 1)
                last.verseEnd = verse
            else if (verse > 0)
                runs.push({ verseStart: verse, verseEnd: verse })
        }
        return runs
    }
    /// How many service items Add makes: one for each run.
    readonly property int addItemCount: tab.verseRuns.length

    /// Book names the typed reference could mean.
    property var suggestions: []
    // A new list is highlighted at its first book, from its top.
    onSuggestionsChanged: {
        tab.suggestIndex = 0
        tab.suggestionsToTop()
        if (tab.current && tab.suggestions.length > 0) {
            if (!suggestMenu.visible)
                suggestMenu.openAt()
        } else if (suggestMenu.visible) {
            suggestMenu.close()
        }
    }
    /// The highlighted book: what Tab or Return takes.
    property int suggestIndex: 0
    /// Where in the window the pointer last was over the list.
    property point suggestPointer
    /// Where the arrow keys, or a new list, last left the list scrolled to.
    property real suggestKeysY: 0
    /// The translation button's text: the selected Bible's full name (its
    /// abbreviation only when it has no name); the menu's rows show both.
    readonly property string translationLabel: {
        const bibles = tab.session.bibles
        if (bibles.selectedBibleId < 0)
            return qsTr("Select bible…")
        return bibles.selectedBibleName || bibles.selectedBibleAbbreviation || qsTr("Bible")
    }

    /// The padding of a verse on more than one line, above and below together.
    readonly property int rowPadV: 12

    function enter() {
        tab.liveSearch()
    }

    function leave() {
        tab.suggestions = []
    }

    function convertChosen(id) {
        if (!tab.canConvert)
            return
        const run = tab.verseRuns[0]
        const bible = tab.session.bibles.selectedBibleId
        const book = tab.session.bibles.selectedBibleBook
        const chapter = tab.session.bibles.selectedBibleChapter
        tab.panel.saveAsFreeformRequested(tab.dragLabel() + qsTr(" (edit)"), name =>
                                          tab.session.saveBibleAsFreeform(bible, book, chapter, run.verseStart,
                                                                          run.verseEnd, name))
    }

    /// The selected verses as images: a passage per run of verses, as Add
    /// makes service items.
    function exportChosen(id) {
        if (!tab.canExport)
            return
        const bible = tab.session.bibles.selectedBibleId
        const book = tab.session.bibles.selectedBibleBook
        const chapter = tab.session.bibles.selectedBibleChapter
        const ranges = tab.verseRuns
        const label = tab.dragLabel()
        tab.exportImages(label, ranges.length > 1 ? qsTr("Bible passages") : qsTr("Bible passage"),
                         label, (outputId, file) =>
                         tab.session.exporter.exportBibleImages(bible, book, chapter, ranges, outputId, file))
    }

    function searchKeyPressed(key) {
        if (!tab.suggestions.length)
            return false
        if (key === Qt.Key_Down) {
            tab.stepSuggestion(1)
            return true
        }
        if (key === Qt.Key_Up) {
            tab.stepSuggestion(-1)
            return true
        }
        if (key === Qt.Key_Tab) {
            tab.acceptSuggestion(tab.suggestions[tab.suggestIndex])
            return true
        }
        return false
    }

    /// Return in the search field: take the highlighted suggestion, or play
    /// the reference.
    function searchSubmitted() {
        if (tab.suggestions.length > 0) {
            tab.acceptSuggestion(tab.suggestions[tab.suggestIndex])
            return true
        }
        if (!tab.resolved) {
            tab.liveSearch()
            tab.refreshSuggestions()
        }
        if (tab.resolved)
            tab.show.live.playBible(tab.resolved.verse_start, tab.resolved.verse_end)
        return true
    }

    function searchEscaped() {
        if (!tab.suggestions.length)
            return false
        tab.suggestions = []
        return true
    }

    /// The list at its first row. The view goes there itself for a new
    /// model, but a list equal to the last one is not a new model to it.
    function suggestionsToTop() {
        suggestList.positionViewAtBeginning()
        tab.suggestKeysY = suggestList.contentY
    }

    /// Move the highlight by ``step`` rows, scrolling the list to keep it in
    /// sight.
    function stepSuggestion(step) {
        tab.suggestIndex = Math.max(0, Math.min(tab.suggestions.length - 1,
                                                tab.suggestIndex + step))
        suggestList.positionViewAtIndex(tab.suggestIndex, ListView.Contain)
        tab.suggestKeysY = suggestList.contentY
    }

    /// The pointer over row ``index`` takes the highlight, unless it has not
    /// moved in the window and the list is where the arrow keys left it: the
    /// row slid under a still pointer, which is not the operator pointing at
    /// it. The wheel moving the list is, and the highlight stays in sight.
    function pointAtSuggestion(area, index) {
        const p = area.mapToItem(null, area.mouseX, area.mouseY)
        if (p.x === tab.suggestPointer.x && p.y === tab.suggestPointer.y
                && suggestList.contentY === tab.suggestKeysY)
            return
        tab.suggestPointer = p
        tab.suggestIndex = index
    }

    function pickBible(id) {
        tab.session.bibles.selectBible(id)
        tab.verseSelection.clear()
        tab.liveSearch()
    }

    function liveSearch() {
        tab.resolved = null
        if (tab.session.bibles.selectedBibleId < 0) {
            tab.verseSelection.clear()
            return
        }
        const res = tab.session.bibles.resolveBibleRef(tab.search)
        if (res.success) {
            tab.resolved = res
            tab.verseSelection.clear()
        }
    }

    /// Suggest books while the reference does not resolve: as it is typed or
    /// submitted, not as the tab is entered or another Bible picked, since the
    /// window's shortcuts wait while the list is open.
    function refreshSuggestions() {
        if (tab.session.bibles.selectedBibleId < 0 || tab.resolved) {
            tab.suggestions = []
            return
        }
        tab.suggestions = tab.session.bibles.suggestBibleBooks(tab.search)
    }

    /// Put the book ``name`` in place of the typed one, keeping the rest.
    function acceptSuggestion(name) {
        tab.search = tab.session.bibles.withBibleBook(tab.search, name)
        tab.suggestions = []
    }

    function dragPayload() {
        const runs = tab.verseRuns
        if (!runs.length)
            return null
        if (runs.length === 1)
            return { kind: "bible", verseStart: runs[0].verseStart, verseEnd: runs[0].verseEnd }
        return { kind: "bible", ranges: runs }
    }

    /// The current verse alone, as its double-click plays it.
    function activateSelected(live) {
        const verse = tab.verseSelection.current
        if (verse !== null)
            tab.show.live.playBible(verse, verse, live)
    }

    function dragLabel() {
        const book = tab.session.bibles.selectedBibleBook
        const ch = tab.session.bibles.selectedBibleChapter
        if (!tab.verseRuns.length)
            return qsTr("Bible")
        const prefix = book.length ? (book + " " + ch + ":") : ""
        return prefix + tab.verseRuns.map(run => run.verseEnd > run.verseStart
                                               ? run.verseStart + "-" + run.verseEnd
                                               : run.verseStart).join(", ")
    }

    TextMetrics {
        id: twoDigits
        font.pixelSize: Style.fontBody
        font.bold: true
        text: "00"
    }

    LibraryList {
        id: verseList
        anchors.fill: parent
        libraryTab: tab
        // Only when no Bible is on: a reference that finds nothing says so in
        // the search field.
        emptyText: tab.enabledBibles.length === 0
                   ? (tab.session.bibles.bibles.length > 0
                      ? qsTr("Every Bible is switched off")
                      : qsTr("No Bibles imported"))
                   : ""
        emptyHint: tab.session.bibles.bibles.length > 0
                   ? qsTr("Turn one on in Settings › Bibles.")
                   : qsTr("Import one in Settings › Bibles.")
        model: tab.session.bibles.bibleVerses
        delegate: Rectangle {
            id: verseRow
            required property int verseNum
            required property string text

            readonly property bool selected: tab.verseSelection.contains(verseRow.verseNum)

            width: verseList.width - Style.scrollGutter(verseList)
            height: verseText.lineCount > 1 ? Math.ceil(verseText.contentHeight) + tab.rowPadV : Style.listRowH
            color: Style.panelRowBg(verseRow.selected, verseHover.containsMouse)
            radius: Style.radiusSmall

            Text {
                id: verseNumLabel
                x: Style.listRowInset
                // Verses 1 to 99 are all as wide as two digits, so their words line up.
                width: Math.ceil(verseRow.verseNum < 100 ? twoDigits.width : contentWidth)
                horizontalAlignment: Text.AlignRight
                anchors.verticalCenter: parent.verticalCenter
                text: String(verseRow.verseNum)
                color: verseRow.selected ? Style.textStrong : Style.text
                font.pixelSize: Style.fontBody
                font.bold: true
            }

            Text {
                id: verseText
                x: verseNumLabel.x + verseNumLabel.width + Style.listRowLeadGap
                width: Math.max(1, verseRow.width - x - Style.listRowInset)
                anchors.verticalCenter: parent.verticalCenter
                text: verseRow.text
                textFormat: Text.PlainText
                color: verseRow.selected ? Style.textStrong : Style.text
                font.pixelSize: Style.fontBody
                wrapMode: Text.WordWrap
                lineHeight: 1.35
                lineHeightMode: Text.ProportionalHeight
            }

            LibraryRowPress {
                id: verseHover
                libraryTab: tab
                key: verseRow.verseNum
                canDrag: tab.canDragOut
                onDragStarted: function (x, y) {
                    tab.serviceHost.beginLibAddDrag(tab.dragPayload(), tab.dragLabel(), x, y)
                }
                onActivated: function (live) {
                    tab.show.live.playBible(verseRow.verseNum, verseRow.verseNum, live)
                }
            }
        }
    }

    Component {
        id: translationPicker

        OptionField {
            accessibleName: qsTr("Translation")
            options: tab.enabledBibles.map(bible => ({ value: bible.id, label: bible.name,
                                                       note: bible.abbreviation }))
            value: tab.session.bibles.selectedBibleId
            text: tab.translationLabel
            placeholder: false
            menuMaxHeight: 280
            onPressed: tab.panel.clearFieldFocus()
            onClicked: tab.suggestions = []
            onPicked: id => tab.pickBible(id)
        }
    }

    // The books the typed reference could mean, dropped down from the search
    // field. The list never takes the keyboard: the arrow keys, Tab and Return
    // reach it through ``searchKeyPressed`` and ``searchSubmitted``.
    // Without ``typedIn`` or an ``opener``, so a press on the field closes the
    // list and still lands in the field.
    AppMenu {
        id: suggestMenu
        objectName: "bookSuggestions"
        anchorItem: tab.searchAnchor
        opener: null
        focus: false
        keepAnchorClear: true
        minWidth: Math.max(120, tab.searchAnchor ? tab.searchAnchor.width : 0)
        maxHeight: 180
        // It stays on the side with room for a full list as books come and go.
        itemsTallest: suggestMenu.maxHeight
        onClosed: {
            if (tab.suggestions.length)
                tab.suggestions = []
        }

        // A window resized under it closes it, as a press outside does; the
        // next key opens it again, placed for the window as it is then.
        // Not placed again here: the field moves only once the layouts
        // catch up with the new size, after this.
        Connections {
            // The overlay, which the menu is in; ``Overlay.overlay`` here
            // would be looked up from this object, which has no window.
            target: suggestMenu.parent
            enabled: suggestMenu.visible
            function onWidthChanged() { suggestMenu.close() }
            function onHeightChanged() { suggestMenu.close() }
        }

        ListView {
            id: suggestList
            objectName: "bookSuggestionsList"
            readonly property int rowHeight: 22
            readonly property real rowsHeight:
                Math.max(0, suggestList.count * (suggestList.rowHeight + suggestList.spacing) - suggestList.spacing)
            width: parent ? parent.width : 0
            height: Math.min(suggestList.rowsHeight, suggestMenu.itemsRoom)
            clip: true
            model: tab.suggestions
            spacing: 1
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentHeight > height + 0.5
            // Not sticky: the rows do not grow with the width, and a gutter
            // kept once they fit would leave room to scroll under one row.
            ScrollBar.vertical: AppScrollBar { stickyGutter: false }

            delegate: Rectangle {
                id: suggestRow
                required property int index
                required property var modelData
                readonly property bool current: tab.suggestIndex === suggestRow.index
                width: suggestList.width - Style.scrollGutter(suggestList)
                height: suggestList.rowHeight
                radius: Style.radiusSmall
                color: suggestRow.current ? Style.menuCurrent : "transparent"
                Text {
                    anchors.fill: parent
                    anchors.leftMargin: Style.menuInset
                    anchors.rightMargin: 4
                    verticalAlignment: Text.AlignVCenter
                    text: String(suggestRow.modelData)
                    textFormat: Text.PlainText
                    color: suggestRow.current ? Style.textStrong : Style.text
                    font.pixelSize: Style.fontSmall
                    elide: Text.ElideRight
                }
                ClickArea {
                    id: suggestHover
                    onEntered: tab.pointAtSuggestion(suggestHover, suggestRow.index)
                    onPositionChanged: tab.pointAtSuggestion(suggestHover, suggestRow.index)
                    onClicked: tab.acceptSuggestion(String(suggestRow.modelData))
                }
            }
        }
    }
}
