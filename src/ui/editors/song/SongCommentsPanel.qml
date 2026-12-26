pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Comments page of the song editor (library songs only): the operator's notes
// on the song. The song is SongEditState (`dialog`).
ScrollPage {
    id: panel

    /// The song editor's state.
    required property SongEditState dialog

    PageHeader {
        width: panel.columnWidth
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
