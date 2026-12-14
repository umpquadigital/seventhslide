pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// Topics & Comments page of the song editor (library songs only): the words
// that group the song (Christmas, Communion) and the operator's notes on it.
// The song is SongEditState (`dialog`).
ScrollPage {
    id: panel

    /// The song editor's state. Every `panel.dialog.` below is this panel's
    /// interface to it.
    required property SongEditState dialog
    /// A topic is being typed, not added yet.
    readonly property bool typing: topicField.typing

    PageHeader {
        width: panel.columnWidth
        title: qsTr("Topics & Comments")
        text: qsTr("Topics group songs by season or subject, like Christmas or Thanksgiving, so "
                   + "you can find them in the library. Comments are notes for whoever uses "
                   + "this song next.")
    }

    GroupHeading {
        text: qsTr("Topics")
    }
    TagField {
        id: topicField
        width: panel.columnWidth
        tags: panel.dialog.topics
        placeholder: qsTr("Add a topic…")
        onAdded: function (text) { panel.dialog.addTopic(text) }
        onRemoved: function (index) { panel.dialog.removeTopic(index) }
    }

    GroupHeading {
        text: qsTr("Comments")
    }
    DialogTextArea {
        width: panel.columnWidth
        height: 150
        text: panel.dialog.commentsText
        placeholder: qsTr("Notes about this song")
        escapeClearsFocus: true
        onEdited: function (value) { panel.dialog.commentsText = value }
    }
}
