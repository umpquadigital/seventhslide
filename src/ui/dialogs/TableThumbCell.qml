import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A table row's thumbnail, a column of its own, inset as a cell's words are:
// the picture at ``url`` in the well's dark, and until it is in (or in its
// place when there is none) the list glyph, as the Library's rows show a file
// without a picture. Configure Programs' services and programs.
Item {
    id: cell

    /// The picture; "" for none.
    property string url: ""
    property int thumbW: 64
    property int thumbH: 36
    /// The picture's objectName, for tests to find it by.
    property string imageName: ""

    Layout.preferredWidth: cell.thumbW + 16
    Layout.fillHeight: true

    Rectangle {
        x: 8
        anchors.verticalCenter: parent.verticalCenter
        width: cell.thumbW
        height: cell.thumbH
        radius: 2
        color: Style.thumbWell
        clip: true

        Image {
            id: thumb
            objectName: cell.imageName
            anchors.fill: parent
            visible: status === Image.Ready
            source: cell.url
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: true
            sourceSize: Qt.size(cell.thumbW * 2, cell.thumbH * 2)
        }
        Image {
            anchors.centerIn: parent
            visible: thumb.status !== Image.Ready
            width: Math.min(18, parent.height - 4)
            height: width
            source: Icons.url("list", Style.textCaption, 2)
            sourceSize: Qt.size(18, 18)
        }
    }
}
