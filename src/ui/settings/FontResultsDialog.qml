pragma ComponentBehavior: Bound

import QtQuick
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

    ListView {
        id: fontResultList
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(fontResultList.contentHeight, 300)
        spacing: 8
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.results
        delegate: Column {
            id: fontResult
            required property var modelData
            width: ListView.view.width
            spacing: 1
            Text {
                width: parent.width
                text: fontResult.modelData.file
                color: Style.text
                font.pixelSize: Style.fontBody
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }
            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: fontResult.modelData.text
                color: fontResult.modelData.ok ? Style.textSoft : Style.textWarning
                font.pixelSize: Style.fontSmall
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
