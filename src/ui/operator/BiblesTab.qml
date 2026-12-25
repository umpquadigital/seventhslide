pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// The library's Bibles tab: a translation picker in the toolbar, a reference
// typed into the search field (resolved live, with book-name suggestions) and
// the chapter's verses, selected with the usual list rules and dragged (or
// added) onto the service.
LibraryTab {
    id: tab

    /// The search field, for the suggestions to drop down from.
    property Item searchAnchor: null

    /// Save verses ``verseStart``-``verseEnd`` as a new Freeform item.
    signal saveAsFreeformRequested(int verseStart, int verseEnd, string name)
    signal menusCloseRequested()

    searchPlaceholder: qsTr("Search a reference…")
    onSearchChanged: {
        if (tab.current)
            tab.liveSearch()
    }
    toolbarExtra: translationPicker

    addableSelectionCount: tab.selectedVerses.length
    offersConvert: true
    canConvert: tab.addItemCount === 1 && !!tab.session && tab.session.bibles.selectedBibleId >= 0
    exportChoices: [{ id: "images", label: qsTr("As images…"), icon: "image" }]
    canExport: tab.addItemCount > 0 && !!tab.session && tab.session.bibles.selectedBibleId >= 0

    /// The Bibles switched on: the ones offered.
    readonly property var enabledBibles: tab.session ? tab.session.bibles.bibles.filter(b => b.enabled) : []

    // The reference the search field resolved to.
    property int verseStart: 1
    property int verseEnd: 1
    property bool refResolved: false

    marqueeSelection: tab.verseSelection

    /// The selected verses of the current chapter (by verse number, in
    /// reading order; may be non-contiguous).
    readonly property ListSelection verseSelection: ListSelection {
        model: tab.session ? tab.session.bibles.bibleVerses : null
        keyRole: BibleVerseListModel.VerseNumRole
        rowOrder: true
        view: verseList
    }
    readonly property var selectedVerses: tab.verseSelection.keys
    /// How many service items Add makes: one per run of consecutive verses.
    readonly property int addItemCount: MultiSelect.consecutiveRuns(tab.selectedVerses).length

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
        const bibles = tab.session ? tab.session.bibles : null
        if (!bibles || bibles.selectedBibleId < 0)
            return qsTr("Select bible…")
        return bibles.selectedBibleName || bibles.selectedBibleAbbreviation || qsTr("Bible")
    }

    /// The padding of a verse on more than one line, above and below together.
    readonly property int rowPadV: 12

    function enter() {
        tab.suggestions = []
        tab.liveSearch()
    }

    function leave() {
        tab.suggestions = []
    }

    function clearSelection() {
        tab.verseSelection.clear()
        tab.verseSelection.endMarquee()
    }

    function closeMenus() {
        tab.menusCloseRequested()
    }

    function convertChosen(id) {
        if (!tab.canConvert)
            return
        const runs = tab.verseRuns()
        if (!runs.length)
            return
        const label = tab.dragLabel()
        const name = label.length ? (label + qsTr(" (edit)")) : qsTr("Untitled")
        tab.saveAsFreeformRequested(runs[0].start, runs[0].end, name)
    }

    /// The selected verses as images: a passage per run of verses, as Add
    /// makes service items.
    function exportChosen(id) {
        if (id !== "images" || !tab.canExport)
            return
        const ranges = tab.verseRuns().map(r => ({ verseStart: r.start, verseEnd: r.end }))
        const label = tab.dragLabel()
        tab.exportImages(label, ranges.length > 1 ? qsTr("Bible passages") : qsTr("Bible passage"),
                         label, (outputId, file) =>
                         tab.session.exporter.exportBibleImages(ranges, outputId, file))
    }

    function addToService() {
        if (!tab.canAdd)
            return
        tab.applyLibraryPayload(tab.dragPayload())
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
        if (!tab.refResolved)
            tab.liveSearch()
        if (tab.session && tab.refResolved)
            tab.show.live.playBible(tab.verseStart, tab.verseEnd)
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
        if (!tab.session)
            return
        tab.session.bibles.selectBible(id)
        tab.closeMenus()
        tab.verseStart = 1
        tab.verseEnd = 1
        tab.verseSelection.clear()
        tab.refResolved = false
        tab.liveSearch()
    }

    /// Resolve the typed reference as it changes; suggest books while it
    /// does not resolve.
    function liveSearch() {
        if (!tab.session)
            return
        tab.closeMenus()
        tab.refResolved = false
        if (tab.session.bibles.selectedBibleId < 0) {
            tab.suggestions = []
            tab.verseSelection.clear()
            return
        }
        const res = tab.session.bibles.resolveBibleRef(tab.search)
        if (res && res.success) {
            tab.refResolved = true
            tab.verseStart = res.verse_start
            tab.verseEnd = res.verse_end
            tab.verseSelection.clear()
            tab.suggestions = []
            return
        }
        tab.refreshSuggestions()
    }

    function refreshSuggestions() {
        if (!tab.session || tab.session.bibles.selectedBibleId < 0 || tab.refResolved) {
            tab.suggestions = []
            return
        }
        tab.suggestions = tab.session.bibles.suggestBibleBooks(tab.search)
    }

    /// Put the book ``name`` in place of the typed one, keeping the rest.
    function acceptSuggestion(name) {
        if (!name || !name.length || !tab.session)
            return
        tab.search = tab.session.bibles.withBibleBook(tab.search, name)
        tab.suggestions = []
    }

    function verseRuns() {
        return MultiSelect.consecutiveRuns(tab.selectedVerses)
    }

    function dragPayload() {
        const ranges = tab.verseRuns().map(run => ({ verseStart: run.start, verseEnd: run.end }))
        if (!ranges.length)
            return null
        if (ranges.length === 1)
            return { kind: "bible", verseStart: ranges[0].verseStart, verseEnd: ranges[0].verseEnd }
        return { kind: "bible", ranges: ranges }
    }

    /// The current verse alone, as its double-click plays it.
    function activateSelected(live) {
        const verse = tab.verseSelection.current
        if (tab.session && verse !== null)
            tab.show.live.playBible(verse, verse, live)
    }

    function dragLabel() {
        const book = tab.session && tab.session.bibles.selectedBibleBook
                     ? String(tab.session.bibles.selectedBibleBook) : ""
        const ch = tab.session ? tab.session.bibles.selectedBibleChapter : 0
        const runs = tab.verseRuns()
        if (!runs.length)
            return qsTr("Bible")
        const prefix = book.length ? (book + " " + ch + ":") : ""
        return prefix + runs.map(run => run.end > run.start ? run.start + "-" + run.end : run.start).join(", ")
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
        selection: tab.verseSelection
        // Only when no Bible is on: a reference that finds nothing says so in
        // the search field.
        emptyText: tab.enabledBibles.length === 0
                   ? (tab.session && tab.session.bibles.bibles.length > 0
                      ? qsTr("Every Bible is switched off")
                      : qsTr("No Bibles imported"))
                   : ""
        emptyHint: tab.session && tab.session.bibles.bibles.length > 0
                   ? qsTr("Turn one on in Settings › Bibles.")
                   : qsTr("Import one in Settings › Bibles.")
        model: tab.session ? tab.session.bibles.bibleVerses : null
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
                selection: tab.verseSelection
                key: verseRow.verseNum
                canDrag: tab.canDragOut
                onDragStarted: function (x, y) {
                    tab.beginLibAdd(tab.dragPayload(), tab.dragLabel(), verseHover, x, y)
                }
                onActivated: function (live) {
                    if (tab.session)
                        tab.show.live.playBible(verseRow.verseNum, verseRow.verseNum, live)
                }
            }
        }
    }

    // The translation picker, at the start of the toolbar.
    Component {
        id: translationPicker

        Item {
            implicitHeight: Style.controlH

            DropdownField {
                id: selectBtn
                anchors.fill: parent
                accessibleName: qsTr("Translation")
                text: tab.translationLabel
                open: menu.visible
                onPressed: tab.interacted()
                onClicked: {
                    tab.suggestions = []
                    menu.toggle()
                }
            }

            Connections {
                target: tab
                function onMenusCloseRequested() {
                    if (menu.visible)
                        menu.close()
                }
            }

            AppMenu {
                id: menu
                objectName: "translationMenu"
                anchorItem: selectBtn
                minWidth: Math.max(120, selectBtn.width)
                maxHeight: 280

                Repeater {
                    model: menu.visible ? tab.enabledBibles : []
                    delegate: MenuItemRow {
                        id: bibleOpt
                        required property var modelData
                        checkable: true
                        checked: tab.session !== null
                                 && tab.session.bibles.selectedBibleId === bibleOpt.modelData.id
                        label: bibleOpt.modelData.name
                        shortcut: bibleOpt.modelData.abbreviation
                        onTriggered: tab.pickBible(bibleOpt.modelData.id)
                    }
                }
            }
        }
    }

    // The books the typed reference could mean, dropped down from the search
    // field. The list never takes the keyboard: the arrow keys, Tab and Return
    // reach it through ``searchKeyPressed`` and ``searchSubmitted``.
    // Without ``typedIn``, as it can open while something else has the
    // keyboard (on text left in the field), and closing would then take the
    // keyboard out of the field and back there. Without an ``opener``, so a
    // press on the field closes the list and still lands in the field.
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
                MouseArea {
                    id: suggestHover
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: tab.pointAtSuggestion(suggestHover, suggestRow.index)
                    onPositionChanged: tab.pointAtSuggestion(suggestHover, suggestRow.index)
                    onClicked: tab.acceptSuggestion(String(suggestRow.modelData))
                }
            }
        }
    }
}
