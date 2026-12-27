import QtQuick
import SeventhSlide

// The marquee ``selection`` is drawing over its view. Its corners are in the
// view's content, so the view's scroll is taken off them.
Rectangle {
    id: root
    required property ListSelection selection
    readonly property Flickable view: root.selection.view

    parent: root.view
    visible: root.selection.marqueeActive && width >= 2 && height >= 2
    x: Math.min(root.selection.marqueeX1, root.selection.marqueeX2)
       - (root.view ? root.view.contentX : 0)
    y: Math.min(root.selection.marqueeY1, root.selection.marqueeY2)
       - (root.view ? root.view.contentY : 0)
    width: Math.abs(root.selection.marqueeX2 - root.selection.marqueeX1)
    height: Math.abs(root.selection.marqueeY2 - root.selection.marqueeY1)
    z: 80
    color: Style.marqueeFill
    border.color: Style.marqueeEdge
    radius: 1
}
