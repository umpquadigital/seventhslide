import QtQuick
import SeventhSlide

// A press that becomes a drag once it has moved past a few pixels, in any
// direction. Its release then still comes as ``released``, and as ``clicked``
// where it is over the area: whoever handles those asks ``dragged`` first. See
// ReorderMouseArea for a grip that only moves a row along its list.
MouseArea {
    id: area

    /// Whether a press may become a drag.
    property bool draggable: true
    /// The last press became a drag; it stays so until the next press.
    property bool dragged: false

    property real _pressX: 0
    property real _pressY: 0

    /// The pointer at ``x``, ``y`` of this area. The first ``dragMoved`` comes
    /// with ``dragStarted``.
    signal dragStarted(real x, real y)
    signal dragMoved(real x, real y)
    signal dropped(real x, real y)
    /// The press was taken away in the middle of a drag.
    signal dragCanceled()

    hoverEnabled: true
    preventStealing: area.draggable

    onPressed: function (mouse) {
        area.dragged = false
        area._pressX = mouse.x
        area._pressY = mouse.y
    }
    onPositionChanged: function (mouse) {
        if (!area.pressed || !area.draggable)
            return
        const dx = mouse.x - area._pressX
        const dy = mouse.y - area._pressY
        if (!area.dragged && dx * dx + dy * dy > Style.dragStart * Style.dragStart) {
            area.dragged = true
            area.dragStarted(mouse.x, mouse.y)
        }
        if (area.dragged)
            area.dragMoved(mouse.x, mouse.y)
    }
    onReleased: function (mouse) {
        if (area.dragged)
            area.dropped(mouse.x, mouse.y)
    }
    onCanceled: {
        if (area.dragged)
            area.dragCanceled()
    }
}
