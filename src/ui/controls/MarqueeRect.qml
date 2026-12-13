import QtQuick
import SeventhSlide

// The marquee ``selection`` is drawing over ``view`` (the selection's own by
// default), shown while the selection draws it there. It lies on the view,
// over what it scrolls, so the view's scroll is taken off the marquee's
// corners, which are in the view's content.
Rectangle {
    id: root
    required property ListSelection selection
    property Flickable view: root.selection.view

    parent: root.view
    visible: root.selection.marqueeActive && root.selection.view === root.view
             && width >= 2 && height >= 2
    x: Math.min(root.selection.marqueeX1, root.selection.marqueeX2)
       - (root.view ? root.view.contentX : 0)
    y: Math.min(root.selection.marqueeY1, root.selection.marqueeY2)
       - (root.view ? root.view.contentY : 0)
    width: Math.abs(root.selection.marqueeX2 - root.selection.marqueeX1)
    height: Math.abs(root.selection.marqueeY2 - root.selection.marqueeY1)
    z: 80
    color: Style.marqueeFill
    border.width: 1
    border.color: Style.marqueeEdge
    radius: 1
}
