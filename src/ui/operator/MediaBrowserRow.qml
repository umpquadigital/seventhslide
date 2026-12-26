import QtQuick
import SeventhSlide

// One entry of a MediaBrowser in list view: a row, its thumbnail and name.
MediaBrowserItem {
    id: row
    width: ListView.view.width - Style.scrollGutter(ListView.view)
    height: Style.listRowH
    border.width: row.dropHere ? 1 : 0
    border.color: Style.listAccentSel

    thumbWell.x: Style.listRowInset
    thumbWell.y: (row.height - row.thumbWell.height) / 2
    thumbWell.width: Style.listRowThumbW
    thumbWell.height: Style.listRowThumbH
    pictureSize: Qt.size(Style.listRowThumbW * 2, Style.listRowThumbH * 2)
    glyphSize: 18

    // A file not here yet says where it is, at the end of its row.
    ArrivalMark {
        id: rowArrival
        anchors.right: parent.right
        anchors.rightMargin: Style.listRowInset
        anchors.verticalCenter: parent.verticalCenter
        maxWidth: parent.width / 2
        arrival: row.kind === "file" ? row.browser.arrivalOf(row.filename) : ({})
    }

    Text {
        anchors.left: row.thumbWell.right
        anchors.leftMargin: Style.listRowLeadGap
        anchors.right: rowArrival.visible ? rowArrival.left : parent.right
        anchors.rightMargin: Style.listRowInset
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        verticalAlignment: Text.AlignVCenter
        text: row.kind === "parent" ? ".." : row.name
        textFormat: Text.PlainText
        color: row.selected ? Style.textStrong : Style.text
        font.pixelSize: Style.fontBody
        elide: Text.ElideRight
    }
}
