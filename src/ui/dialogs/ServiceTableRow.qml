import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One service in the Services window's table: a thumbnail of its first
// slide, its name, its date and its time, the one loaded in the service
// list's blue, in the header's columns (``thumbW``, ``dateW``, ``timeW``,
// padding and all). A service with no date says so, quietly; one with no
// slide to show has a glyph in its thumbnail's place. Its words are
// ServiceBrowser's roles; ``thumbUrl`` is ServiceThumbs'.
TableRow {
    id: row

    required property var serviceId
    required property string name
    required property string dateLabel
    required property string timeLabel
    required property bool isOpen
    /// The thumbnail; "" for none.
    property string thumbUrl: ""
    /// How many items the service holds, said under its name; -1 for
    /// nothing said.
    property int itemCount: -1
    property int thumbW: 64
    property int thumbH: 36
    property int dateW: 132
    property int timeW: 84

    live: row.isOpen
    implicitHeight: row.thumbH + 8

    TableThumbCell {
        url: row.thumbUrl
        thumbW: row.thumbW
        thumbH: row.thumbH
        imageName: "serviceThumb"
    }
    TableGroove {}
    // The name, and under it how many items the service holds.
    TableNameCell {
        text: row.name
        itemCount: row.itemCount
        selected: row.selected
        live: row.live
    }
    TableGroove {}
    TableTextCell {
        Layout.preferredWidth: row.dateW
        text: row.dateLabel.length ? row.dateLabel : qsTr("No date")
        ink: !row.dateLabel.length ? Style.textCaption : (row.live ? Style.text : Style.textSoft)
    }
    TableGroove {}
    TableTextCell {
        Layout.preferredWidth: row.timeW
        text: row.timeLabel
        ink: row.live ? Style.text : Style.textSoft
    }
}
