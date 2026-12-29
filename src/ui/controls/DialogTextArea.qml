import QtQuick
import SeventhSlide
import "../js/InSight.js" as InSight

// Several lines typed, wrapped, and scrolled to keep the caret in sight.
// ``text``, ``edited`` and ``escapeClearsFocus`` work as DialogField's do.
//
//   DialogTextArea { text: dialog.notes; placeholder: qsTr("Notes")
//                    onEdited: function (value) { dialog.notes = value } }
FocusScope {
    id: area

    property string text
    property string placeholder
    property bool escapeClearsFocus: false
    /// No face or edge of its own: it fills a well, which has both.
    property bool bare: false
    readonly property bool typing: input.activeFocus

    signal edited(string value)

    /// Set while ``edited`` runs, so the caller writing ``text`` back is the
    /// answer to the keystroke, not news.
    property bool _emitting: false

    implicitWidth: Style.fieldLongW
    implicitHeight: 150

    onTextChanged: {
        if (!area._emitting && input.text !== area.text)
            input.text = area.text
    }

    Rectangle {
        visible: !area.bare
        anchors.fill: parent
        radius: Style.radiusSmall
        color: input.activeFocus ? Style.fieldFaceFocus : Style.fieldFace
        border.color: input.activeFocus ? Style.focusEdge
                    : (hover.containsMouse ? Style.controlEdgeHover : Style.controlEdge)
    }

    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.IBeamCursor
        onClicked: input.forceActiveFocus()
    }

    ScrollArea {
        id: flick
        anchors.fill: parent
        anchors.margins: 1
        contentHeight: input.height
        // The words are at least the view's height and do not grow with its
        // width, so the bar shows only while they run past it.
        stickyGutter: false

        TextEdit {
            id: input
            Accessible.name: area.placeholder
            focus: true
            width: flick.width - Style.scrollGutter(flick)
            // At least the area's height, so a click below the words types.
            height: Math.max(implicitHeight, flick.height)
            leftPadding: 9
            rightPadding: 9
            topPadding: 7
            bottomPadding: 7
            color: Style.text
            font.pixelSize: Style.fontBody
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            Component.onCompleted: text = area.text
            // Only typing is an edit: setting the text can change it too (a
            // line break written as \r\n reads back as \n).
            onTextChanged: {
                if (!activeFocus || text === area.text)
                    return
                area._emitting = true
                try {
                    area.edited(text)
                } finally {
                    area._emitting = false
                }
            }
            onActiveFocusChanged: {
                if (!activeFocus && text !== area.text)
                    text = area.text
            }
            onCursorRectangleChanged: InSight.caret(input, flick)
            Keys.onEscapePressed: function (event) {
                if (!area.escapeClearsFocus) {
                    event.accepted = false
                    return
                }
                area.focus = false
            }

            Text {
                x: input.leftPadding
                y: input.topPadding
                visible: !input.text.length && !input.activeFocus
                text: area.placeholder
                color: Style.fieldPlaceholder
                font.pixelSize: Style.fontBody
            }
        }
    }
}
