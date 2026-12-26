import QtQuick
import QtQuick.Layouts

// A square glyph ``side`` across, drawn at that size so it is sharp. It keeps
// its side in a layout and out of one, whatever its source.
Image {
    id: glyph
    required property real side

    width: glyph.side
    height: glyph.side
    Layout.preferredWidth: glyph.side
    Layout.preferredHeight: glyph.side
    sourceSize: Qt.size(glyph.side, glyph.side)
}
