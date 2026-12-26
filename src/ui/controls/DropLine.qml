import QtQuick
import SeventhSlide

// The line where a dragged entry would land: across the top of its parent, or
// its foot.
Rectangle {
    id: line
    property bool atFoot: false

    anchors.left: parent.left
    anchors.right: parent.right
    // Not a top or a bottom anchor: with both set, as it changes sides, it
    // would be stretched between them.
    y: line.atFoot ? parent.height - height : 0
    height: 2
    color: Style.accent
}
