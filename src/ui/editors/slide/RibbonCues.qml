pragma ComponentBehavior: Bound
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

    /// Make ``change`` to the cue's label. A box may show it as a verse number,
    /// so typing in one ends first.
    function relabel(change) {
        tab.dialog.endTextEdit(true)
        tab.dialog.report(change())
    }

    RibbonGroup {
        row1: [
            RibbonButton {
                objectName: "ribbonLineControl"
                icon: "cue"
                label: qsTr("Line control")
                on: tab.lineControl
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
                    tab.dialog.endTextEdit(true)
                    if (tab.dialog.report(tab.cues.insert("")))
                        tab.dialog.beginCueInlineRename(tab.cues.index)
                }
            },
            RibbonButton {
                objectName: "ribbonDeleteCue"
                icon: "trash"
                hint: qsTr("Delete cue")
                enabled: tab.cues.canDelete
                onClicked: {
                    tab.dialog.endTextEdit(true)
                    tab.dialog.report(tab.cues.remove())
                }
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
                onAsked: function (change) { tab.relabel(change) }
            },
            CueLabelNumber {
                named: "ribbonCue"
                cues: tab.cues
                onAsked: function (change) { tab.relabel(change) }
            }
        ]
        row2: [
            // A verse played twice running: the cue starts the repeat, which
            // the indicator then shows as a section of its own.
            RibbonButton {
                objectName: "ribbonCueNewSection"
                label: qsTr("Starts repeat")
                enabled: !!tab.cue.can_start_section
                on: !!tab.cue.section_start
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
