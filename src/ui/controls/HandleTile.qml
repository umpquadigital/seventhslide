import QtQuick
import SeventhSlide

// The square tile at the start of a row, with a glyph: a Library tab's, an
// output's. ``draggable``, it is the row's drag handle - the caller puts its
// ReorderMouseArea inside - and it lights up under the pointer so it reads as
// one. Without, it is just the tile.
Rectangle {
    id: tile
    /// A glyph URL to draw, or none.
    property string iconSource: ""
    property bool draggable: false
    readonly property bool hovered: hover.hovered

    implicitWidth: Style.tileSize
    implicitHeight: Style.tileSize
    radius: Style.radiusSmall
    color: tile.draggable && hover.hovered ? Style.tileHoverBg : Style.tileBg
    border.color: tile.draggable && hover.hovered ? Style.tileHoverEdge : Style.tileEdge

    HoverHandler {
        id: hover
        enabled: tile.draggable
        cursorShape: Qt.OpenHandCursor
    }
    Image {
        visible: tile.iconSource.length > 0
        anchors.centerIn: parent
        width: 14
        height: 14
        source: tile.iconSource
        sourceSize: Qt.size(14, 14)
    }
}
