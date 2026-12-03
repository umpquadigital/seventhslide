pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// A release's notes in a well, as GitHub's page lays them out: headings,
// bulleted and numbered items, paragraphs, all plain text. It keeps one
// height; notes longer than it scroll. Hidden while there are none. Shown
// under a newer release in Settings' Updates & Tools and in a signage
// machine's Updates.
ListWell {
    id: well

    /// The notes' blocks: ``{kind, text, marker, depth}`` each
    /// (``AppUpdater.notes``, ``ReleaseNotes.notes``).
    required property var notes

    // One height, whatever the notes: longer ones scroll.
    implicitHeight: 140
    visible: well.notes.length > 0

    WellPane {
        Layout.fillWidth: true
        Layout.fillHeight: true
        showHeader: false

        Flickable {
            id: notesView
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.rightMargin: Style.scrollGap
            topMargin: 10
            bottomMargin: 12
            leftMargin: 14
            rightMargin: Style.scrollGutter(notesView)
            contentWidth: notesView.width - notesView.leftMargin - notesView.rightMargin
            contentHeight: notesColumn.implicitHeight
            clip: true
            interactive: notesView.contentHeight + notesView.topMargin
                         + notesView.bottomMargin > notesView.height
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}

            Column {
                id: notesColumn
                width: notesView.contentWidth

                Repeater {
                    model: well.notes
                    delegate: Item {
                        id: block
                        required property var modelData
                        required property int index
                        readonly property string kind: block.modelData.kind
                        readonly property bool item: block.kind === "item"
                        // A heading after other text stands off it; an
                        // item follows the one before closely.
                        readonly property int gap: block.index === 0 ? 0
                            : block.kind === "heading" ? 12
                            : block.item ? 3 : 8

                        width: notesColumn.width
                        height: body.implicitHeight + block.gap

                        Text {
                            id: marker
                            visible: block.item
                            x: block.modelData.depth * 16
                            y: block.gap
                            // Room for a number as long as "10.".
                            width: Math.max(16, marker.implicitWidth + 6)
                            text: block.modelData.marker
                            color: Style.textCaption
                            font.pixelSize: Style.fontBody
                        }
                        Text {
                            id: body
                            x: block.item ? marker.x + marker.width : 0
                            y: block.gap
                            width: block.width - body.x
                            text: block.modelData.text
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: block.kind === "heading" ? Style.textStrong
                                 : block.kind === "code" ? Style.textCaption : Style.text
                            font.family: block.kind === "code" ? Platform.monoFamily
                                                               : Application.font.family
                            font.pixelSize: block.kind === "code" ? Style.fontSmall
                                                                  : Style.fontBody
                            font.weight: block.kind === "heading" ? Font.DemiBold
                                                                  : Font.Normal
                            lineHeight: 1.15
                        }
                    }
                }
            }
        }
    }
}
