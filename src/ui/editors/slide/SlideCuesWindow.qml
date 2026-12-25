pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide
import "../../js/InSight.js" as InSight

// The Edit cues window: a Freeform's cues in a list, and the one picked beside
// it as the song editor has a verse, its words and its chords over them. Each
// change goes to the document as it is made, all of them one step to undo once
// Done keeps them; Cancel takes them back.
// A cue is one line: Enter splits it in two, and lines pasted are a cue each.
// A cue that already runs over several lines keeps them.
ModalWindow {
    id: root
    // Over the slide editor.
    z: Style.editorZ + 1
    discardName: "cuesDiscardConfirm"

    required property SlideEditState dialog
    readonly property SlideCuesSession cues: root.dialog.edit ? root.dialog.edit.cues : null
    readonly property EditorError error: EditorError {}

    /// The cues listed, kept until they read differently.
    property var rows: []
    /// The cue's text as the words were loaded with, and as they hold it now.
    property string loaded: ""
    property string draft: ""
    /// The words are being loaded or tidied, not typed.
    property bool loading: false
    /// The cues and what was picked as it opened, which Cancel goes back to.
    property var before: ({})

    function show() {
        if (!root.cues || !root.cues.lineControl)
            return
        root.dialog.commitCueInlineRename()
        root.dialog.closeEdits()
        root.dialog.edit.objects.beginGesture()
        root.before = {
            rows: JSON.stringify(root.cues.rows),
            slide: root.dialog.edit.slides.index,
            cue: root.cues.index,
            // A copy: the list itself follows what is selected.
            objects: Array.from(root.dialog.edit.objects.selectedIds)
        }
        root.error.clear()
        if (root.cues.index < 0)
            root.cues.select(0)
        root.open = true
        root.load()
        Qt.callLater(words.forceActiveFocus)
    }
    function hasChanges() {
        return root.draft !== root.loaded || JSON.stringify(root.cues.rows) !== root.before.rows
    }
    /// A chord being typed lands on its word, to be asked about with the rest.
    function dismissInner() {
        if (chordField.inputFocused)
            words.forceActiveFocus()
        return false
    }
    /// Cancel: every change since it opened is taken back.
    function close() {
        const edit = root.dialog.edit
        root.open = false
        edit.objects.cancelGesture()
        edit.slides.select(root.before.slide)
        if (root.cues.index !== root.before.cue)
            root.cues.select(root.before.cue)
        edit.objects.selectIds(root.before.objects)
    }
    function done() {
        if (!root.keep())
            return
        root.dialog.edit.objects.endGesture()
        root.open = false
        root.dialog.cueShown(root.cues.index)
    }

    // ---- the cue picked ----------------------------------------------------
    /// Put the cue picked in the words, the caret at ``at``.
    function load(at = 0) {
        const next = root.cues.rows
        if (JSON.stringify(next) !== JSON.stringify(root.rows)) {
            const y = list.contentY
            root.rows = next
            list.forceLayout()
            list.contentY = y
        }
        root.showPicked()
        root.loading = true
        VerseEditor.load(words, String(root.cues.current.text || ""), "")
        VerseEditor.applySpacing(words)
        root.loaded = VerseEditor.markup(words)
        root.draft = root.loaded
        root.loading = false
        words.cursorPosition = Math.min(at, words.length)
        root.followCaret()
        // Where a character sits is known once the words are laid out.
        Qt.callLater(chords.refresh)
    }
    function showPicked() {
        list.forceLayout()
        list.positionViewAtIndex(root.cues.index, ListView.Contain)
    }
    /// The words or a chord changed: read them again.
    function capture() {
        if (root.loading)
            return
        root.loading = true
        VerseEditor.sanitize(words, "")
        VerseEditor.applySpacing(words)
        root.draft = VerseEditor.markup(words)
        root.loading = false
        root.followCaret()
        if (root.splits)
            Qt.callLater(root.split)
    }
    function followCaret() {
        chords.refresh()
        if (!chordField.inputFocused)
            chordField.text = VerseEditor.chordAt(words)
    }
    /// The words hold more than the one line their cue is.
    readonly property bool splits: root.draft.indexOf("\n") >= 0 && root.loaded.indexOf("\n") < 0
    /// Keep the words typed as the cue's, each line past the first as a cue of
    /// its own after it. False, with why, when one was refused.
    function keep() {
        // A chord being typed lands on its word first.
        if (chordField.inputFocused)
            words.forceActiveFocus()
        if (root.draft === root.loaded)
            return true
        if (!root.error.report(root.splits ? root.cues.split(root.draft) : root.cues.rename(root.draft)))
            return false
        root.loaded = root.draft
        return true
    }
    /// The last of the lines is the cue picked, the caret where it was in it.
    function split() {
        const typed = words.getText(0, words.cursorPosition)
        if (root.splits && root.keep())
            root.load(typed.length - 1 - Math.max(typed.lastIndexOf("\n"), typed.lastIndexOf("\u2029")))
    }
    /// Keep the words, make ``edit`` (a cues call, which answers with why not),
    /// and load what is picked after it.
    function change(edit) {
        if (root.keep() && root.error.report(edit()))
            root.load()
        words.forceActiveFocus()
    }
    function pick(index) {
        if (index < 0 || index >= root.rows.length || !root.keep())
            return
        root.cues.select(index)
        root.load()
        words.forceActiveFocus()
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.cuesWindowW, parent.width - 40)
        height: Math.min(Style.cuesWindowH, parent.height - 40)
        title: qsTr("Edit cues")
        errorText: root.error.text
        acceptLabel: qsTr("Done")
        onCanceled: root.cancel()
        onAccepted: root.done()

        ColumnLayout {
            anchors.fill: parent
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                // Over the cues: the picked one's label, then adding,
                // duplicating and deleting it. As wide as they are.
                RowLayout {
                    Layout.preferredWidth: cuePane.width + 2
                    Layout.fillWidth: false
                    spacing: 6
                    CueLabelPicker {
                        objectName: "cuesLabel"
                        bar: true
                        fieldWidth: 124
                        cues: root.cues
                        onAsked: function (change) { root.change(change) }
                    }
                    CueLabelNumber {
                        named: "cuesLabel"
                        cues: root.cues
                        onAsked: function (change) { root.change(change) }
                    }
                    Item { Layout.fillWidth: true }
                    AppButton {
                        objectName: "cuesAdd"
                        hint: qsTr("New cue")
                        size: "control"
                        iconSource: Icons.url("plus", ink)
                        onClicked: root.change(() => root.cues.insert(""))
                    }
                    AppButton {
                        objectName: "cuesDuplicate"
                        hint: qsTr("Duplicate cue")
                        size: "control"
                        iconSource: Icons.url("copy", ink)
                        onClicked: root.change(() => root.cues.duplicate())
                    }
                    AppButton {
                        objectName: "cuesDelete"
                        hint: qsTr("Delete cue")
                        size: "control"
                        iconSource: Icons.url("trash", ink)
                        enabled: !!root.cues && root.cues.canDelete
                        onClicked: root.change(() => root.cues.remove())
                    }
                }
                Item { Layout.fillWidth: true }
                // Over the words: the chord of the word the caret is in, as in
                // the song editor. Cleared, it comes off.
                DialogField {
                    id: chordField
                    objectName: "cuesChord"
                    Layout.preferredWidth: 72
                    placeholder: qsTr("Chord")
                    /// The words it was opened on, highlighted from and to: a
                    /// click elsewhere moves the caret before it lets go.
                    property int from: 0
                    property int to: 0
                    /// Their chord as it stands: Enter commits, and leaving
                    /// the field does again.
                    property string was: ""
                    onInputFocusedChanged: {
                        if (!chordField.inputFocused) {
                            root.followCaret()
                            return
                        }
                        chordField.from = words.selectionStart
                        chordField.to = words.selectionEnd
                        chordField.was = VerseEditor.chordAt(words)
                        chordField.selectAll()
                    }
                    onCommitted: function (v) {
                        const name = v.trim()
                        if (name === chordField.was)
                            return
                        chordField.was = name
                        const caret = words.cursorPosition
                        const moved = words.selectionStart !== chordField.from || words.selectionEnd !== chordField.to
                        words.select(chordField.from, chordField.to)
                        VerseEditor.setChord(words, name)
                        root.capture()
                        if (moved)
                            words.cursorPosition = caret
                        root.followCaret()
                    }
                    onSubmitted: words.forceActiveFocus()
                }
            }

            ListWell {
                Layout.fillWidth: true
                Layout.fillHeight: true

                WellPane {
                    id: cuePane
                    Layout.fillHeight: true
                    Layout.preferredWidth: Math.max(240, Math.floor(parent.width * 0.44))
                    title: qsTr("Cues")
                    WellList {
                        id: list
                        objectName: "cuesList"
                        model: root.rows
                        // Its height comes after the cue is picked, as the window opens.
                        onHeightChanged: root.showPicked()
                        delegate: PickRow {
                            id: cueRow
                            required property int index
                            required property var modelData
                            /// What the row reads: the words as typed so far
                            /// for the cue picked.
                            readonly property string words: {
                                if (!cueRow.selected)
                                    return cueRow.modelData.words || cueRow.modelData.chords
                                return VerseEditor.plainPreview(root.draft).replace(/\s+/g, " ").trim()
                                    || chords.marks.map(m => m.label).join("  ")
                            }
                            selected: !!root.cues && cueRow.index === root.cues.index
                            code: cueRow.modelData.code
                            title: cueRow.words.length ? cueRow.words : qsTr("(empty)")
                            dimmed: !cueRow.words.length
                            onClicked: root.pick(cueRow.index)
                        }
                    }
                }
                WellPane {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    ruleLeft: true
                    title: qsTr("Words")
                    Flickable {
                        id: flick
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.margins: 6
                        contentWidth: width - Style.scrollGutter(flick)
                        contentHeight: words.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        flickableDirection: Flickable.VerticalFlick
                        ScrollBar.vertical: AppScrollBar {}

                        TextEdit {
                            id: words
                            objectName: "cuesWords"
                            width: flick.width - Style.scrollGutter(flick)
                            height: Math.max(implicitHeight, flick.height)
                            leftPadding: 6
                            rightPadding: 6
                            // Room for the first line's chords.
                            topPadding: 16
                            bottomPadding: 4
                            color: Style.text
                            font.pixelSize: Style.fontBody
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            persistentSelection: true
                            // Keep the caret in view as it moves past either edge.
                            onCursorRectangleChanged: InSight.caret(words, flick)
                            textFormat: TextEdit.RichText
                            Keys.priority: Keys.BeforeItem
                            onWidthChanged: Qt.callLater(chords.refresh)
                            onTextChanged: root.capture()
                            onCursorPositionChanged: if (!root.loading) root.followCaret()
                            Keys.onPressed: function (event) { event.accepted = root.wordsKey(event) }
                        }
                        VerseChordMarks {
                            id: chords
                            words: words
                        }
                    }
                }
            }
        }
    }

    /// A key pressed in the words that does more than type; true when it did.
    function wordsKey(event) {
        if (event.matches(StandardKey.Paste)) {
            // A line each, the blank ones between verses left out.
            const lines = Clipboard.text().split(/\r?\n/).filter(line => line.trim().length)
            VerseEditor.insertPlain(words, lines.join("\n"))
            return true
        }
        const caret = words.cursorRectangle
        // A Mac's arrow keys count as the keypad's.
        const plain = (event.modifiers & ~Qt.KeypadModifier) === 0
        switch (event.key) {
        case Qt.Key_Return:
        case Qt.Key_Enter:
            // At the end, a new cue; before it, what follows is one.
            if (root.loaded.indexOf("\n") >= 0)
                return false
            if (words.selectionStart >= words.length)
                root.change(() => root.cues.insert(""))
            else
                VerseEditor.insertPlain(words, "\n")
            return true
        case Qt.Key_Tab:
            // To the word's chord; Enter there comes back.
            chordField.focusInput()
            return true
        case Qt.Key_Backtab:
            words.nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
            return true
        case Qt.Key_Backspace:
            // An empty cue goes, back to the one before it; not one that
            // Backspace held down has just emptied.
            if (words.length || event.isAutoRepeat || !root.cues.canDelete || root.cues.index < 1)
                return false
            root.removeBack()
            return true
        case Qt.Key_Up:
            if (!plain || caret.y > words.topPadding + 4 || root.cues.index < 1)
                return false
            root.pick(root.cues.index - 1)
            return true
        case Qt.Key_Down:
            if (!plain || root.cues.index >= root.rows.length - 1
                    || caret.y + caret.height < words.topPadding + words.contentHeight - 4)
                return false
            root.pick(root.cues.index + 1)
            return true
        }
        return false
    }
    function removeBack() {
        const before = root.cues.index - 1
        root.change(() => root.cues.remove())
        root.pick(before)
        words.cursorPosition = words.length
    }
}
