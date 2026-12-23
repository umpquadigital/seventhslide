pragma ComponentBehavior: Bound

import QtQuick
import QtQml.Models
import SeventhSlide

// How a song is played, as rows of a form: the key it is played in, that
// key's name when it has two, and the capo. A library song's are on its
// Details page (SongDetailsPanel) and a service item's own on its Key & Capo
// page (SongPlayPanel), in the GroupList each declares this in (a Repeater,
// its rows go where it is). The song is SongEditState (`dialog`).
Repeater {
    id: rows

    /// The song editor's state. Every `rows.dialog.` below is this
    /// component's interface to it.
    required property SongEditState dialog

    model: ObjectModel {
        // The key it is played in, a semitone a step from how the chords
        // are written; the chords in the lyrics stay as written.
        SettingRow {
            label: qsTr("Play in")
            hint: rows.dialog.playHint
            Row {
                spacing: 6
                AppButton {
                    objectName: "playReset"
                    size: "control"
                    visible: rows.dialog.keyView.moved
                    label: qsTr("As written")
                    onClicked: rows.dialog.resetTranspose()
                }
                AppButton {
                    objectName: "playDown"
                    hint: qsTr("Key down")
                    size: "control"
                    iconSource: Icons.url("down", ink)
                    onClicked: rows.dialog.stepTranspose(-1)
                }
                Text {
                    objectName: "playKey"
                    // Room for the widest key, "F♯m", or a move, "+11".
                    width: 44
                    height: Style.controlH
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: rows.dialog.keyView.playing.length
                          ? rows.dialog.keyView.playing
                          : rows.dialog.offsetText(rows.dialog.keyView.offset)
                    color: Style.textBright
                    font.pixelSize: Style.fontBody
                    font.bold: true
                    elide: Text.ElideRight
                }
                AppButton {
                    objectName: "playUp"
                    hint: qsTr("Key up")
                    size: "control"
                    iconSource: Icons.url("up", ink)
                    onClicked: rows.dialog.stepTranspose(1)
                }
            }
        }
        // Only for a key with two names, such as F♯ and G♭.
        SettingRow {
            visible: rows.dialog.keyView.spellings.length > 0
            label: qsTr("Name the key")
            SegmentedControl {
                objectName: "playSpelling"
                // As wide as the Capo field under it, the names sharing it.
                width: Style.fieldShortW
                stretch: true
                options: rows.dialog.keyView.spellings.map(choice => choice.label)
                current: Math.max(0, rows.dialog.keyView.spellings.findIndex(
                                      choice => choice.label === rows.dialog.keyView.playing))
                onChosen: function (index) {
                    rows.dialog.playSpelling = rows.dialog.keyView.spellings[index].value
                }
            }
        }
        SettingRow {
            label: qsTr("Capo")
            hint: rows.dialog.capoHint
            NumberField {
                objectName: "capoField"
                compact: true
                height: Style.controlH
                fieldWidth: Style.fieldShortW
                minValue: 0
                maxValue: SongKeys.maxCapo
                live: true
                tabFocus: true
                value: rows.dialog.capoFret
                onCommit: function (n) { rows.dialog.capoFret = n }
            }
        }
    }
}
