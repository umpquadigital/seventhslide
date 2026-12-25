pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Song editor, in a WindowShell: Lyrics (title, order, verses), then for a
// library song Details (authors, music and copyright) and Topics & Comments,
// and for a service item Key & Capo (how that service plays it). A theme
// change in the order is set on the Lyrics page, whose well shows the theme
// changes while one is picked.
// SongEditState holds the song and every edit to it; this is the sheet
// around its panels, plus the pieces only a view has: the drag ghost, the
// theme picker and map editor, the arrangement name prompt, focus.
ModalWindow {
    id: root

    required property SessionFacade session
    /// The show whose outputs the song's themes are picked for, and whose
    /// rundown holds a service item's copy.
    required property ShowConsole show
    /// The tab showing: "lyrics", "authors", "topics", "play".
    property alias tab: songEditState.tab

    open: songEditState.open
    discardName: "songDiscardConfirm"
    discardBlurb: qsTr("Closing the editor now loses what you have not saved.")

    SongEditState {
        id: songEditState
        session: root.session
        show: root.show
        themeMapEditor: mapEditor
        onArrangementNameAsked: function (mode, initial) {
            arrangementNamePrompt.mode = mode
            arrangementNamePrompt.ask(initial)
        }
        onChordRewriteAsked: chordRewriteConfirm.open = true
    }

    /// Edit the song of rundown item ``id``; changes stay in that service.
    function openItem(id) {
        songEditState.openItem(id)
    }

    /// Edit library song ``id``.
    function openLibrary(id) {
        songEditState.openLibrary(id)
    }

    /// Start a new library song.
    function openNewLibrary() {
        songEditState.openNewLibrary()
    }

    function closeThemePicker() {
        themePicker.close()
    }

    function clearFieldFocus() {
        lyricsPanel.clearFieldFocus()
    }

    function close() {
        root.clearFieldFocus()
        root.closeThemePicker()
        songEditState.close()
    }

    function save() {
        if (songEditState.save())
            root.close()
    }

    function hasChanges() {
        return songEditState.hasChanges()
    }

    /// The theme picker over it, or a drag; with none, the field being
    /// typed in lets go, keeping what it holds.
    function dismissInner() {
        if (themePicker.open) {
            root.closeThemePicker()
            return true
        }
        if (songEditState.verseDragActive) {
            songEditState.cancelVerseOrderDrag()
            return true
        }
        if (songEditState.chipDragActive) {
            songEditState.cancelChipOrderDrag()
            return true
        }
        root.clearFieldFocus()
        return false
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.songWindowW, parent.width - 40)
        height: Math.min(Style.songWindowH, parent.height - 40)
        title: qsTr("Song")
        pages: songEditState.libraryMode
               ? [{ id: "lyrics", label: qsTr("Lyrics"), icon: "song" },
                  { id: "authors", label: qsTr("Details"), icon: "feather" },
                  { id: "topics", label: qsTr("Topics & Comments"), icon: "tag" }]
               : [{ id: "lyrics", label: qsTr("Lyrics"), icon: "song" },
                  { id: "play", label: qsTr("Key & Capo"), icon: "sliders" }]
        page: songEditState.tab
        onPageActivated: function (id) { root.showTab(id) }
        errorText: songEditState.errorText
        acceptEnabled: songEditState.dirty || detailsPanel.typing || topicsPanel.typing
        saveKeyScope: root
        onCanceled: root.cancel()
        onAccepted: root.save()

        MouseArea {
            id: modalClickAway
            anchors.fill: parent
            focus: true
            onClicked: root.clearFieldFocus()

            SongLyricsPanel {
                id: lyricsPanel
                anchors.fill: parent
                visible: songEditState.tab === "lyrics"
                dialog: songEditState
                ghostLayer: root
                focusSink: modalClickAway
            }
            SongDetailsPanel {
                id: detailsPanel
                anchors.fill: parent
                visible: songEditState.tab === "authors" && songEditState.libraryMode
                dialog: songEditState
            }
            SongTopicsPanel {
                id: topicsPanel
                anchors.fill: parent
                visible: songEditState.tab === "topics" && songEditState.libraryMode
                dialog: songEditState
            }
            SongPlayPanel {
                anchors.fill: parent
                visible: songEditState.tab === "play" && !songEditState.libraryMode
                dialog: songEditState
            }
        }
    }

    // Ghost chip while dragging a verse (reorder or play-order) or reordering
    // chips. Over the whole window; its position is in this item's
    // coordinates (the lyrics panel's ghostLayer).
    Rectangle {
        visible: songEditState.orderGhostActive
        z: 2
        width: ghostLabel.implicitWidth + 14
        height: 24
        // The ghost is a synthesized badge, not a copy of the grabbed row,
        // so it hangs from a fixed hotspot near its own left edge. Binding
        // (rather than assigning on each move) keeps it under the cursor
        // when the badge resizes to a different verse code mid-drag.
        x: lyricsPanel.orderGhostX - Math.min(12, width / 2)
        y: lyricsPanel.orderGhostY - height / 2
        radius: Style.radiusSmall
        color: SongText.isThemeCode(songEditState.chipDragCode) ? Style.chipThemeBg
             : (SongText.isTitleCode(songEditState.chipDragCode) ? Style.chipTitleBg : Style.chipVerseBg)
        border.color: Style.accent
        opacity: 0.95

        Text {
            id: ghostLabel
            anchors.centerIn: parent
            text: songEditState.chipDragActive
                  ? songEditState.chipLabel(songEditState.chipDragCode)
                  : songEditState.verseDragCode
            textFormat: Text.PlainText
            color: SongText.isThemeCode(songEditState.chipDragCode) ? Style.chipThemeInk
                 : (SongText.isTitleCode(songEditState.chipDragCode) ? Style.chipTitleInk : Style.chipVerseInk)
            font.pixelSize: Style.fontSmall
            font.bold: true
        }
    }

    ThemePickerDialog {
        id: themePicker
        show: root.show
    }

    // A slot edits the map of the selected theme chip, which is written back
    // to the chip after each change.
    ThemeMapEditor {
        id: mapEditor
        show: root.show
        picker: themePicker
        scope: "song"
        inheritChoices: songEditState.themeInheritChoices
        previousMap: songEditState.previousThemeMap
        editable: songEditState.selectedThemeCode.length > 0
        onEdited: songEditState.flushSelectedChipMap()
    }

    // Asked before the chords are written out as they are played.
    AppDialog {
        id: chordRewriteConfirm
        objectName: "songChordRewriteConfirm"
        title: songEditState.keyView.readable
               ? qsTr("Rewrite the chords in %1?").arg(songEditState.keyView.playing)
               : qsTr("Rewrite the chords as played?")
        blurb: qsTr("Every chord is written as it is played now, and the song is then played "
                    + "as written. Cancel in the song editor still leaves the song as it was.")
        acceptLabel: qsTr("Rewrite")
        onOpenChanged: if (!open && root.open) root.forceActiveFocus()
        onAccepted: songEditState.rewriteChordsAsPlayed()
    }
    AppPromptDialog {
        id: arrangementNamePrompt
        property string mode: "new"
        title: arrangementNamePrompt.mode === "new" ? qsTr("New arrangement")
                                                     : qsTr("Rename arrangement")
        placeholder: qsTr("Arrangement name")
        acceptLabel: arrangementNamePrompt.mode === "new" ? qsTr("Create") : qsTr("Rename")
        onAccepted: songEditState.submitArrangementName(arrangementNamePrompt.mode,
                                                        arrangementNamePrompt.value)
    }

    /// Switch to page ``id``, letting go of whatever the page being left had
    /// in hand: a field's focus, a drag, an open menu.
    function showTab(id) {
        root.clearFieldFocus()
        songEditState.cancelVerseOrderDrag()
        songEditState.cancelChipOrderDrag()
        songEditState.closeAuthor()
        songEditState.tab = id
    }
}
