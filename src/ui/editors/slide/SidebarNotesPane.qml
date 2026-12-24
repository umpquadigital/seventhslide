import QtQuick
import SeventhSlide

// Notes: the slide's speaker notes, saved with the slide, in a well headed by
// the slide's number.
Rectangle {
    id: notesPane
    required property SlideEditState dialog
    readonly property SlideSlidesSession slides: notesPane.dialog.edit.slides
    objectName: "sideNotesPane"
    anchors.fill: parent
    radius: Style.radiusLarge
    color: Style.wellBg
    border.color: Style.wellEdge
    clip: true

    Rectangle {
        id: head
        x: 1
        y: 1
        width: parent.width - 2
        height: 26
        color: Style.wellHead
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Style.groupRule
        }
        Text {
            x: 10
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Slide %1").arg(notesPane.slides.index + 1)
            color: Style.textSoft
            font.pixelSize: Style.fontBody
            font.bold: true
        }
    }
    DialogTextArea {
        id: notesEdit
        objectName: "sideNotes"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: head.bottom
        anchors.bottom: parent.bottom
        anchors.margins: Style.wellPad + 1
        // The slide's notes; what is typed is written through as
        // it goes, one undo step for the whole sitting.
        text: notesPane.slides.notes
        placeholder: qsTr("Speaker notes for this slide")
        onEdited: function (value) { notesPane.dialog.report(notesPane.slides.setNotes(value)) }
        onTypingChanged: {
            if (notesEdit.typing)
                notesPane.dialog.edit.objects.beginGesture()
            else
                notesPane.dialog.edit.objects.endGesture()
        }
    }
}
