pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// What each file added on Settings' Fonts page came to.
AppDialog {
    id: root

    /// Each file's name, whether it was added, and what came of it: { file,
    /// ok, text }.
    property var results: []
    /// A line under them, or "".
    property string note: ""

    function show(results, note) {
        root.results = results
        root.note = note
        root.open = true
    }

    title: qsTr("Add fonts")
    acknowledge: true
    cardWidth: Style.modalWideW
    onClosed: root.results = []

    GroupList {
        Layout.fillWidth: true

        Flickable {
            id: resultFlick
            width: parent.width
            height: Math.min(resultRows.implicitHeight, 300)
            contentWidth: resultFlick.width - Style.scrollGutter(resultFlick)
            contentHeight: resultRows.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}

            Column {
                id: resultRows
                width: resultFlick.contentWidth

                Repeater {
                    model: root.results
                    delegate: GroupRow {
                        id: resultRow
                        required property var modelData

                        Text {
                            Layout.fillWidth: true
                            text: resultRow.modelData.file
                            color: Style.text
                            font.pixelSize: Style.fontBody
                            elide: Text.ElideMiddle
                        }
                        Text {
                            Layout.preferredWidth: Math.min(implicitWidth, Style.fieldLongW)
                            horizontalAlignment: Text.AlignRight
                            wrapMode: Text.WordWrap
                            text: resultRow.modelData.text
                            color: resultRow.modelData.ok ? Style.textCaption : Style.textWarning
                            font.pixelSize: Style.fontSmall
                        }
                    }
                }
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: root.note.length > 0
        wrapMode: Text.WordWrap
        text: root.note
        color: Style.textWarning
        font.pixelSize: Style.fontSmall
    }
}
