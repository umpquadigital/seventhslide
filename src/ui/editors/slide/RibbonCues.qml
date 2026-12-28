import QtQuick
import SeventhSlide

// The Cues tab: line control, the cues, the picked cue's label, and the chord
// of the words being edited. A cue is renamed on its row, by a double-click.
// What a text box shows of its cues is in the sidebar (SidebarCuesSection).
Row {
    id: tab
    required property SlideEditState dialog
    readonly property SlideCuesSession cues: tab.dialog.edit.cues
    readonly property bool lineControl: tab.cues.lineControl
    readonly property var cue: tab.cues.current

    /// Make ``edit``, a change to the cues, once typing has ended; whether it
    /// went through.
    function change(edit) {
        tab.dialog.endTextEdit(true)
        return tab.dialog.report(edit())
    }

    RibbonGroup {
        row1: [
            RibbonButton {
                objectName: "ribbonLineControl"
                icon: "cue"
                label: qsTr("Line control")
                toggled: tab.lineControl
                onClicked: tab.dialog.toggleLineControl()
            }
        ]
    }
    RibbonGroup {
        enabled: tab.lineControl
        row1: [
            RibbonButton {
                objectName: "ribbonInsertCue"
                icon: "plus"
                label: qsTr("Insert cue")
                onClicked: {
                    if (tab.change(() => tab.cues.insert("")))
                        tab.dialog.beginCueInlineRename(tab.cues.index)
                }
            },
            RibbonButton {
                objectName: "ribbonDeleteCue"
                icon: "trash"
                hint: qsTr("Delete cue")
                enabled: tab.cues.canDelete
                onClicked: tab.change(() => tab.cues.remove())
            }
        ]
        row2: [
            RibbonButton {
                objectName: "ribbonEditCues"
                icon: "list"
                label: qsTr("Edit cues")
                onClicked: tab.dialog.cuesAsked()
            }
        ]
    }
    RibbonGroup {
        enabled: tab.lineControl
        row1: [
            CueLabelPicker {
                objectName: "ribbonCueLabel"
                label: qsTr("Label")
                fieldWidth: 160
                cues: tab.cues
                onAsked: edit => tab.change(edit)
            },
            CueLabelNumber {
                named: "ribbonCue"
                cues: tab.cues
                // Ending the typing on the slide takes the keys from any field:
                // a number being stepped gets them back.
                onAsked: function (edit) {
                    const keys = tab.Window.activeFocusItem
                    tab.change(edit)
                    if (keys instanceof TextInput)
                        keys.forceActiveFocus()
                }
            }
        ]
        row2: [
            // A verse played twice running: the cue starts the repeat, which
            // the indicator then shows as a section of its own.
            RibbonButton {
                objectName: "ribbonCueNewSection"
                label: qsTr("Starts repeat")
                enabled: !!tab.cue.can_start_section
                toggled: !!tab.cue.section_start
                onClicked: tab.dialog.report(tab.cues.setSectionStart(!tab.cue.section_start))
            }
        ]
    }
    RibbonGroup {
        row1: [
            // The chord of the words highlighted in the box, or of the word
            // the caret is in.
            Row {
                spacing: 6
                enabled: tab.dialog.editingChords
                opacity: enabled ? 1 : Style.offOpacity
                height: Style.ribbonH
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Chord")
                    color: Style.textCaption
                    font.pixelSize: Style.ribbonCaption
                }
                DialogField {
                    id: chordField
                    objectName: "ribbonCaretChord"
                    accessibleName: qsTr("Chord")
                    /// Typed in since it last set a chord: Enter sets it, and
                    /// leaving the field after it sets no other.
                    property bool typed: false
                    anchors.verticalCenter: parent.verticalCenter
                    width: 70
                    text: tab.dialog.caretChord
                    onEdited: chordField.typed = true
                    onCommitted: function (v) {
                        if (chordField.typed)
                            tab.dialog.setCaretChord(v)
                        chordField.typed = false
                    }
                }
            }
        ]
    }
}
