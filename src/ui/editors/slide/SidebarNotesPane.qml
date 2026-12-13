import QtQuick
import SeventhSlide

// Notes: the slide's speaker notes, saved with the slide
SidebarSlidePane {
    id: notesPane
    required property SlideEditState dialog
    objectName: "sideNotesPane"
    anchors.fill: parent
    readonly property SlideSlidesSession slides: notesPane.dialog.edit ? notesPane.dialog.edit.slides : null
    slideIndex: notesPane.slides ? notesPane.slides.index : -1

    DialogTextArea {
        id: notesEdit
        objectName: "sideNotes"
        anchors.fill: parent
        anchors.margins: Style.wellPad
        // The slide's notes; what is typed is written through as
        // it goes, one undo step for the whole sitting.
        text: notesPane.slides ? String(notesPane.slides.notes || "") : ""
        placeholder: qsTr("Speaker notes for this slide")
        onEdited: function (value) {
            if (notesPane.slides)
                notesPane.dialog.report(notesPane.slides.setNotes(value))
        }
        onTypingChanged: {
            if (!notesPane.dialog.edit)
                return
            if (notesEdit.typing)
                notesPane.dialog.edit.objects.beginGesture()
            else
                notesPane.dialog.edit.objects.endGesture()
        }
    }
}
