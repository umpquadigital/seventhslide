pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Key & Capo page of the song editor, for a song in a service or a signage
// program: the key its chords are written in, then the key and capo it is
// played in there. A library song's are on its Details page. The song is
// SongEditState (`dialog`).
ScrollPage {
    id: panel

    /// The song editor's state. Every `panel.dialog.` below is this panel's
    /// interface to it.
    required property SongEditState dialog

    PageHeader {
        width: panel.columnWidth
        title: qsTr("Key & Capo")
        text: qsTr("Play this song in another key or with a capo. The library’s song and the "
                   + "chords in the lyrics stay as they are.")
    }

    GroupHeading {
        text: qsTr("Music")
    }
    GroupList {
        width: panel.columnWidth

        // What Play in moves from. It is not changed here, only shown.
        SettingRow {
            label: qsTr("Written in")
            hint: panel.dialog.keyView.readable
                  ? "" : qsTr("The song names no key, so the chords move by semitones")
            Text {
                objectName: "writtenKey"
                text: panel.dialog.keyView.written
                color: Style.textBright
                font.pixelSize: Style.fontBody
                font.bold: true
            }
        }
        SongPlayRows {
            dialog: panel.dialog
        }
    }
}
