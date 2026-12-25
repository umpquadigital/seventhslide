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

    ListWell {
        id: resultWell
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(300, resultList.contentHeight + resultList.topMargin
                                              + resultList.bottomMargin + 2 * resultWell.edge)

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            WellList {
                id: resultList
                model: root.results
                stickyGutter: false

                delegate: Rectangle {
                    id: resultRow
                    required property var modelData
                    readonly property alias rowKeys: keys
                    readonly property alias tabPasses: keys.passed

                    width: resultList.width - resultList.leftMargin - resultList.rightMargin
                    height: Math.max(Style.listRowH, resultText.implicitHeight + 12)
                    radius: Style.radiusSmall
                    color: Style.panelRowBg(false, false)

                    RowKeys {
                        id: keys
                        well: resultList
                        label: resultRow.modelData.file
                        detail: resultRow.modelData.text
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 10

                        Text {
                            Layout.fillWidth: true
                            text: resultRow.modelData.file
                            textFormat: Text.PlainText
                            color: Style.text
                            font.pixelSize: Style.fontBody
                            elide: Text.ElideMiddle
                        }
                        Text {
                            id: resultText
                            Layout.preferredWidth: Math.min(implicitWidth, Style.fieldLongW)
                            horizontalAlignment: Text.AlignRight
                            wrapMode: Text.WordWrap
                            text: resultRow.modelData.text
                            textFormat: Text.PlainText
                            color: resultRow.modelData.ok ? Style.textCaption : Style.textWarning
                            font.pixelSize: Style.fontSmall
                        }
                    }
                }
            }
        }
    }
    NoteText {
        text: root.note
    }
}
