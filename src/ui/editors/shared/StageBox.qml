pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A slide stage box's overlay: selection chrome, 8 resize handles, and the words
// of a box QML draws itself (a Freeform text box). A theme's stage draws no
// words here: its raster paints every element at its own place in the stack.
// The box being typed into is the stage's own TextEdit, beside these boxes.
Item {
    id: root

    /// The object, as the editor's object list has it.
    required property var obj
    required property SlideEditState dialog
    /// Stage pixels per canvas pixel.
    required property real sc
    property bool selected: false
    property bool editing: false
    property bool resizable: false
    property string contentHtml: ""
    /// Not level, as it is shown.
    property bool turned: false
    /// Over a selected stand-in (a theme's media area, a picture not chosen
    /// yet): what kind of box it is, as chrome.
    property color selectedTint: "transparent"

    visible: selected || editing || contentHtml.length > 0

    Rectangle {
        anchors.fill: parent
        visible: root.selected || root.editing
        color: root.selected
               ? Qt.alpha(Style.lyricsOutline, 0.08)
               : "transparent"
        border.width: root.editing ? 2 : 1
        border.color: root.editing ? Style.canvasGuide : Style.lyricsOutline
        radius: 2
    }

    Rectangle {
        anchors.fill: parent
        visible: root.selectedTint.a > 0 && root.selected
        color: root.selectedTint
    }

    // Clip the words the way the output painter clips to the box.
    // Resize handles stay outside this item so they remain grabable.
    Item {
        anchors.fill: parent
        z: 1
        clip: true
        visible: !root.editing && root.contentHtml.length > 0
        // Only what stands in for the object's pixels fades. The selection and
        // its handles stay opaque: a faint object is as easy to grab.
        opacity: root.obj.opacity

        // As tall as its words and moved to where they sit: a TextEdit's own
        // vertical alignment lays the words out anew but leaves them drawn
        // where they were.
        TextEdit {
            id: boxText
            anchors.left: parent.left
            anchors.right: parent.right
            height: boxText.contentHeight
            y: {
                if (root.obj.valign === "top")
                    return 0
                if (root.obj.valign === "bottom")
                    return parent.height - boxText.height
                return (parent.height - boxText.height) / 2
            }
            readOnly: true
            enabled: false
            selectByMouse: false
            activeFocusOnPress: false
            textFormat: TextEdit.RichText
            // The system's own text is hinted to lie level.
            Binding on renderType {
                when: root.turned
                value: TextEdit.QtRendering
            }
            text: root.contentHtml
            color: String(root.obj.font_color)
            font.family: root.dialog.painted(root.obj.font_family)
            font.pixelSize: Math.max(8, Math.round(root.obj.font_size * root.sc))
            font.bold: root.obj.bold
            font.italic: root.obj.italic
            font.underline: root.obj.underline
            font.capitalization: root.dialog.objectCapitalization(root.obj)
            horizontalAlignment: root.dialog.objectAlign(root.obj)
            wrapMode: TextEdit.WordWrap
            readonly property real lineHeight: root.obj.line_height
            function applyLineHeight() { TextEditTools.setLineHeight(boxText, boxText.lineHeight) }
            onLineHeightChanged: Qt.callLater(boxText.applyLineHeight)
            onTextChanged: Qt.callLater(boxText.applyLineHeight)
            Component.onCompleted: Qt.callLater(boxText.applyLineHeight)
        }
    }

    Repeater {
        model: root.resizable && root.selected && !root.editing
               ? [Qt.point(0, 0), Qt.point(0.5, 0), Qt.point(1, 0), Qt.point(1, 0.5),
                  Qt.point(1, 1), Qt.point(0.5, 1), Qt.point(0, 1), Qt.point(0, 0.5)] : []
        delegate: Rectangle {
            required property var modelData
            width: 7
            height: 7
            z: 8
            color: Style.handleFill
            border.color: Style.handleEdge
            x: modelData.x * root.width - width / 2
            y: modelData.y * root.height - height / 2
        }
    }
}
