import QtQuick
import SeventhSlide

// Key & Capo page of the song editor, for a song in a service or a signage
// program. A library song's key and capo are on its Details page.
ScrollPage {
    id: panel

    required property SongEditState dialog

    PageHeader {
        title: qsTr("Key & Capo")
        text: qsTr("Play this song in another key or with a capo. The library’s song and the "
                   + "chords in the lyrics stay as they are.")
    }

    GroupHeading {
        text: qsTr("Music")
    }
    GroupList {
        // What Play in moves from. It is not changed here, only shown.
        SettingRow {
            label: qsTr("Written in")
            Text {
                objectName: "writtenKey"
                text: panel.dialog.keyView.written || qsTr("No key")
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
