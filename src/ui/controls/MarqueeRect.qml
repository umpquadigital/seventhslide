import QtQuick
import SeventhSlide

// The marquee ``selection`` is drawing, over the rows of ``view`` (the
// selection's own by default). A child of the view.
Rectangle {
    id: root
    required property ListSelection selection
    property Flickable view: root.selection.view
    property bool active: root.selection.marqueeActive

    readonly property real cx: root.view ? root.view.contentX : 0
    readonly property real cy: root.view ? root.view.contentY : 0

    visible: root.active && width >= 2 && height >= 2
    x: Math.min(root.selection.marqueeX1, root.selection.marqueeX2) - root.cx
    y: Math.min(root.selection.marqueeY1, root.selection.marqueeY2) - root.cy
    width: Math.abs(root.selection.marqueeX2 - root.selection.marqueeX1)
    height: Math.abs(root.selection.marqueeY2 - root.selection.marqueeY1)
    z: 80
    color: Style.marqueeFill
    border.width: 1
    border.color: Style.marqueeEdge
    radius: 1
}
