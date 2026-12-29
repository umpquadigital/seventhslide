import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Notes: the slide's speaker notes, saved with the slide, in a well headed by
// the slide's number.
ListWell {
    id: notesPane
    required property SlideEditState dialog
    readonly property SlideSlidesSession slides: notesPane.dialog.edit.slides
    objectName: "sideNotesPane"

    WellPane {
        title: qsTr("Slide %1").arg(notesPane.slides.index + 1)

        DialogTextArea {
            id: notesEdit
            objectName: "sideNotes"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.rightMargin: Style.scrollGap
            bare: true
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
}
