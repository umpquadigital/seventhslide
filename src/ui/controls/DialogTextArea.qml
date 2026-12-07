pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// Several lines typed: DialogField's face, focus edge and placeholder, the
// words wrapped, and the view scrolled to keep the caret in sight. As with
// DialogField, ``text`` is what it shows and ``edited`` each change typed
// while it has the keys, which the caller writes back; a change from
// anywhere else shows at once.
// ``typing`` is whether it has the keys. ``escapeClearsFocus`` makes Escape
// leave the area, where otherwise it goes on to the window.
//
//   DialogTextArea { text: dialog.notes; placeholder: qsTr("Notes")
//                    onEdited: function (value) { dialog.notes = value } }
FocusScope {
    id: area

    property string text
    property string placeholder
    property bool escapeClearsFocus: false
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

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: 1
        contentWidth: width - Style.scrollGutter(flick)
        contentHeight: input.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick
        // The words are at least the view's height and do not grow with its
        // width, so the bar shows only while they run past it.
        ScrollBar.vertical: AppScrollBar { stickyGutter: false }

        TextEdit {
            id: input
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
            selectByMouse: true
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
            onCursorRectangleChanged: {
                const r = input.cursorRectangle
                if (r.y < flick.contentY)
                    flick.contentY = r.y
                else if (r.y + r.height > flick.contentY + flick.height)
                    flick.contentY = r.y + r.height - flick.height + input.bottomPadding
            }
            Keys.onEscapePressed: function (event) {
                if (!area.escapeClearsFocus) {
                    event.accepted = false
                    return
                }
                area.focus = false
                event.accepted = true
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
