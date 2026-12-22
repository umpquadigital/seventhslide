pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// One entry of a MediaBrowser in list view: a row, its thumbnail, name and
// count.
Item {
    id: rowWrap
    /// The browser this entry belongs to: its selection, drag and actions.
    /// Typed as the layer MediaBrowser is built on, since MediaBrowser makes
    /// this type and Qt refuses the cycle.
    required property MediaBrowserMove browser
    required property string kind
    required property var entryId
    required property string name
    required property string filename
    required property int count
    required property string thumbUrl
    required property int index
    /// The thumbnail's size, 16:9 or near it.
    readonly property int thumbW: 40
    readonly property int thumbH: 22
    width: ListView.view.width - Style.scrollGutter(ListView.view)
    height: Style.listRowH

    Rectangle {
        id: row
        anchors.fill: parent
        radius: Style.radiusSmall
        readonly property bool selected: rowWrap.kind === "parent"
            ? rowWrap.browser.selectedParent
            : rowWrap.browser.isSelected(rowWrap.kind, rowWrap.entryId, rowWrap.filename)
        readonly property bool dropHere: rowWrap.browser.dropsInto(rowWrap.kind, rowWrap.entryId)
        color: row.dropHere ? Style.panelRowSelHover
             : Style.panelRowBg(row.selected, rowHover.containsMouse)
        border.width: row.dropHere ? 1 : 0
        border.color: row.dropHere ? Style.listAccentSel : "transparent"

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 2
            z: 5
            visible: rowWrap.browser.insertMarkerFor(rowWrap.kind, rowWrap.entryId, "before")
            color: Style.accent
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 2
            z: 5
            visible: rowWrap.browser.insertMarkerFor(rowWrap.kind, rowWrap.entryId, "after")
            color: Style.accent
        }

        // 16:9 thumb / folder / parent glyph
        Rectangle {
            id: listThumbBox
            anchors.left: parent.left
            anchors.leftMargin: Style.listRowInset
            anchors.verticalCenter: parent.verticalCenter
            width: rowWrap.thumbW
            height: rowWrap.thumbH
            radius: 2
            color: Style.thumbWell
            clip: true

            Image {
                id: rowThumb
                anchors.fill: parent
                visible: status === Image.Ready
                source: rowWrap.kind === "file" ? rowWrap.thumbUrl : ""
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                cache: true
                sourceSize: Qt.size(rowWrap.thumbW * 2, rowWrap.thumbH * 2)
            }
            // The glyph until the thumbnail is in, and in its place when
            // there is none (sound, or a file that cannot be read).
            Image {
                anchors.centerIn: parent
                visible: rowThumb.status !== Image.Ready
                width: Math.min(18, parent.height - 4)
                height: width
                source: {
                    if (rowWrap.kind === "parent")
                        return Icons.url("tile/parent", Style.parentGlyph)
                    if (rowWrap.kind === "folder")
                        return Icons.url("tile/folder", Style.iconIdle)
                    return Icons.url("tile/" + rowWrap.browser.kindText.glyph, Style.textCaption)
                }
                fillMode: Image.PreserveAspectFit
                cache: true
                sourceSize: Qt.size(18, 18)
            }
        }

        // A file not here yet says where it is, at the end of its row.
        ArrivalMark {
            id: rowArrival
            anchors.right: parent.right
            anchors.rightMargin: Style.listRowInset
            anchors.verticalCenter: parent.verticalCenter
            maxWidth: parent.width / 2
            arrival: rowWrap.kind === "file" ? rowWrap.browser.arrivalOf(rowWrap.filename) : ({})
        }

        Text {
            anchors.left: listThumbBox.right
            anchors.leftMargin: Style.listRowLeadGap
            anchors.right: rowArrival.visible ? rowArrival.left : parent.right
            anchors.rightMargin: Style.listRowInset
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            verticalAlignment: Text.AlignVCenter
            text: {
                if (rowWrap.kind === "parent")
                    return ".."
                return rowWrap.name
            }
            color: row.selected ? Style.textStrong : Style.text
            font.pixelSize: Style.fontBody
            elide: Text.ElideRight
        }

        MediaBrowserEntryArea {
            id: rowHover
            browser: rowWrap.browser
            kind: rowWrap.kind
            entryId: rowWrap.entryId
            filename: rowWrap.filename
            name: rowWrap.name
            index: rowWrap.index
        }
    }
}
