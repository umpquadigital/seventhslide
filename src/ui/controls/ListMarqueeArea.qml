import QtQuick
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect

// A multi-select list's empty space: a press there clears ``selection`` (or
// keeps it, with a toggle modifier) and draws a marquee over the rows of
// ``selection.view``. Presses on a row or on the scroll bar, and the wheel, go
// through. It lies over the list, anchored to fill its parent.
MouseArea {
    id: area
    required property ListSelection selection
    /// How far past its parent a marquee may start: the padding round the list.
    property real bleed: 0

    /// A marquee is about to begin, from a press in empty space (``toggle``:
    /// the selection is kept). What a press ends ends here: an edit, a drag.
    signal starting(bool toggle)

    anchors.fill: parent
    anchors.margins: -area.bleed
    z: 20
    hoverEnabled: false
    acceptedButtons: Qt.LeftButton
    preventStealing: true

    onPressed: function (mouse) {
        const view = area.selection.view
        if (view) {
            const p = area.mapToItem(view, mouse.x, mouse.y)
            if ((p.x > view.width - Style.scrollGutter(view) && p.x <= view.width
                 && p.y >= 0 && p.y <= view.height)
                    || MultiSelect.isOverListRow(view, p.x, p.y)) {
                mouse.accepted = false
                return
            }
        }
        const toggle = MultiSelect.isToggle(mouse.modifiers)
        area.starting(toggle)
        if (!toggle)
            area.selection.clear()
        area.selection.beginMarquee(area, mouse.x, mouse.y, toggle)
    }
    onPositionChanged: function (mouse) {
        if (!area.pressed || !area.selection.marqueeActive)
            return
        area.selection.updateMarquee(area, mouse.x, mouse.y)
    }
    onReleased: function (mouse) {
        if (area.selection.marqueeActive) {
            area.selection.updateMarquee(area, mouse.x, mouse.y)
            area.selection.endMarquee()
        }
    }
    onCanceled: area.selection.endMarquee()
    onWheel: function (wheel) { wheel.accepted = false }
}
