pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Comments page of the song editor (library songs only): the operator's notes
// on the song.
ScrollPage {
    id: panel

    required property SongEditState dialog

    PageHeader {
        title: qsTr("Comments")
        text: qsTr("Notes for whoever uses this song next.")
    }
    // The gap over a page's first heading.
    Item {
        width: panel.columnWidth
        height: 18
    }
    DialogTextArea {
        width: panel.columnWidth
        text: panel.dialog.commentsText
        placeholder: qsTr("Notes about this song")
        escapeClearsFocus: true
        onEdited: function (value) { panel.dialog.commentsText = value }
    }
}
