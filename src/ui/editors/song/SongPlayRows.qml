pragma ComponentBehavior: Bound

import QtQuick
import QtQml.Models
import SeventhSlide

// How a song is played, as rows of a form: the key it is played in and the
// capo, each picked from a menu. A library song's are on its Details page
// (SongDetailsPanel) and a service item's own on its Key & Capo page
// (SongPlayPanel), in the GroupList each declares this in (a Repeater, its
// rows go where it is). The song is SongEditState (`dialog`).
Repeater {
    id: rows

    /// The song editor's state.
    required property SongEditState dialog
    /// The key Play in moves from. A string of its own, so that the menus are
    /// not made again each time ``keyView`` is.
    readonly property string from: rows.dialog.keyView.from

    model: ObjectModel {
        // The keys to play in, or the semitones to move by where the song's
        // key is not known. The lyrics keep their chords as written.
        SettingRow {
            label: qsTr("Play in")
            DropdownField {
                id: keyField
                objectName: "playIn"
                readonly property var view: rows.dialog.keyView
                /// What a move of ``steps`` semitones is called.
                function moveText(steps) {
                    return steps === 0 ? qsTr("As written") : rows.dialog.offsetText(steps)
                }
                width: Style.fieldShortW
                text: keyField.view.playing.length ? keyField.view.playing
                                                   : keyField.moveText(keyField.view.offset)
                // Until the song has a key or a move, a stand-in.
                placeholder: !keyField.view.written.length && !keyField.view.moved
                open: keyMenu.visible
                onClicked: keyMenu.toggle()

                AppMenu {
                    id: keyMenu
                    anchorItem: keyField
                    minWidth: keyField.width
                    alignRight: true
                    Repeater {
                        model: SongKeys.playChoices(rows.from)
                        delegate: MenuItemRow {
                            required property var modelData
                            checkable: true
                            // A move of 9 is one of -3, an octave up.
                            checked: (modelData.steps - keyField.view.offset) % 12 === 0
                                     && modelData.label === keyField.view.playing
                            label: modelData.label.length ? modelData.label
                                                          : keyField.moveText(modelData.steps)
                            shortcut: modelData.label.length ? keyField.moveText(modelData.steps) : ""
                            onTriggered: {
                                keyMenu.close()
                                if (!checked)
                                    rows.dialog.playIn(modelData.steps, modelData.spelling)
                            }
                        }
                    }
                    MenuRule {
                        visible: rewrite.visible
                    }
                    // Writes the chords out as they are played, once confirmed.
                    // Only for the library's song: a service's copy keeps the
                    // library's chords.
                    MenuItemRow {
                        id: rewrite
                        visible: rows.dialog.libraryMode && keyField.view.moved
                        icon: "edit"
                        label: qsTr("Rewrite chords…")
                        onTriggered: {
                            keyMenu.close()
                            rows.dialog.askChordRewrite()
                        }
                    }
                }
            }
        }
        // Each fret with the shapes it is played with, where the key is known.
        SettingRow {
            label: qsTr("Capo")
            OptionField {
                objectName: "capoField"
                width: Style.fieldShortW
                menuAlignRight: true
                options: SongKeys.capoShapes(rows.from, rows.dialog.transposeSteps,
                                             rows.dialog.playSpelling)
                                 .map((shapes, fret) => ({
                                     value: fret,
                                     label: fret === 0 ? qsTr("None") : String(fret),
                                     note: shapes.length ? qsTr("%1 shapes").arg(shapes) : ""
                                 }))
                value: rows.dialog.capoFret
                onPicked: function (fret) { rows.dialog.capoFret = fret }
            }
        }
    }
}
