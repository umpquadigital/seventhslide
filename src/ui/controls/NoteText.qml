import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A small note under a dialog's fields or a page's rows: what is wrong, or
// what to know. As wide as its layout, in the warning ink unless it is given
// another, and hidden while it has no words.
Text {
    id: note

    Layout.fillWidth: true
    visible: note.text.length > 0
    textFormat: Text.PlainText
    color: Style.textWarning
    font.pixelSize: Style.fontSmall
    wrapMode: Text.Wrap
}
