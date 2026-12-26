import QtQuick
import QtQuick.Controls
import SeventhSlide

ScrollBar {
    id: control
    // Space callers inset via Style.scrollGutter - assigned, not bound, so
    // Flickable contentWidth/delegate width cannot loop through overflow.
    property int reservedWidth: 0
    property int reservedHeight: 0
    /// Extra space between content and the scrollbar track (0 = flush).
    property int contentGap: Style.scrollGap
    /// Flickable bottom/right margin we last wrote (0 if none).
    property int injectedPad: 0
    /// Keep a vertical gutter while giving it back would grow the content
    /// into overflow again (16:9 cards, as tall as they are wide). Off for a
    /// view whose content does not grow with its width, where it would only
    /// keep a bar, and a margin to scroll, once all of it fits.
    property bool stickyGutter: true
    /// The view this bar scrolls. Always attached to a Flickable (ListView and
    /// GridView included); null only while unparented.
    readonly property Flickable flick: control.parent as Flickable
    /// The operator is dragging it.
    readonly property alias dragging: barDrag.pressed

    // Persistently visible when content overflows; hidden when it fits.
    // Compare content vs viewport (epsilon) rather than control.size, which
    // jitters as a float during layout and can hang hidden dialogs.
    readonly property bool overflowing: {
        const flick = control.flick
        if (!flick)
            return false
        return control.vertical ? flick.contentHeight > flick.height + 0.5
                                : flick.contentWidth > flick.width + 0.5
    }
    // Keep the bar painted while a gutter is reserved (sticky 16:9 lists).
    readonly property bool barShown: overflowing || reservedWidth > 0 || reservedHeight > 0
    policy: barShown ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
    implicitWidth: control.vertical ? Style.scrollSize : 100
    implicitHeight: control.vertical ? 100 : Style.scrollSize
    minimumSize: 0.12
    padding: 2
    // Qt's handle drag uses native size; a capped thumb would fly ahead of
    // the cursor. Pointer mapping is handled below against the painted size.
    interactive: false

    // The painted thumb as a fraction of the track: the native size, up to a
    // cap, which prevents a slab handle when content barely overflows.
    readonly property real visualFrac: Math.min(Math.max(control.size, control.minimumSize), 0.28)
    readonly property real trackLen: Math.max(1, control.vertical ? control.availableHeight
                                                                  : control.availableWidth)
    readonly property real visualLen: visualFrac * trackLen
    /// The padding before the track.
    readonly property real _pad: control.vertical ? control.topPadding : control.leftPadding

    /// Where the painted thumb starts in ``length``: the track, or Qt's
    /// handle, which has moved along the track itself.
    function thumbStart(length) {
        const span = 1 - control.size
        return span > 0 ? control.position / span * Math.max(0, length - visualLen) : 0
    }

    function setPositionFromPointer(v, grabOffset) {
        const travel = Math.max(1, trackLen - visualLen)
        const t = Math.min(1, Math.max(0, (v - _pad - grabOffset) / travel))
        control.position = t * Math.max(0, 1 - control.size)
    }

    /// ``px`` is a whole number, as ``injectedPad`` is.
    function setInjectedPad(flick, px) {
        if (!flick)
            return
        const current = control.vertical ? flick.bottomMargin : flick.rightMargin
        if (current !== 0 && current !== injectedPad)
            return
        if (injectedPad === px && current === px)
            return
        injectedPad = px
        if (control.vertical)
            flick.bottomMargin = px
        else
            flick.rightMargin = px
    }

    function syncReserved() {
        const flick = control.flick
        // Without the sticky gutter, a view of no size (a window sized to its
        // page, closed or not laid out yet) is left as it is: all of its page
        // overflows it, and the bar would show for a moment once it opened.
        if (!control.stickyGutter && (!flick || flick.width <= 0 || flick.height <= 0))
            return
        const over = control.overflowing
        // Keep the gutter if restoring width would grow 16:9 content back
        // into overflow (card height scales with width). A horizontal one
        // does not feed card height, so it does not stick.
        if (control.vertical && !over && control.stickyGutter && reservedWidth > 0
                && flick && flick.width > 0) {
            const extra = reservedWidth * flick.contentHeight / flick.width
            if (flick.contentHeight + extra > flick.height + 0.5) {
                setInjectedPad(flick, Math.round(Math.max(
                    0, flick.height + Style.scrollMinOverflow - flick.contentHeight)))
                return
            }
        }
        setInjectedPad(flick, 0)
        const space = over ? Style.scrollSize + control.contentGap : 0
        reservedWidth = control.vertical ? space : 0
        reservedHeight = control.vertical ? 0 : space
    }

    /// Watched by on_FlickExtentChanged: the view or its content resizing
    /// re-checks the gutter.
    readonly property real _flickExtent: {
        const flick = control.flick
        if (!flick)
            return 0
        return control.vertical ? flick.height + flick.contentHeight
                                : flick.width + flick.contentWidth
    }

    // Deferred, and coalesced: reserving the gutter narrows the rows, which
    // can change the content height ``overflowing`` reads. Run from inside
    // its change notification, that re-entered the binding (a binding loop
    // on "overflowing" when a 16:9 list resized). A timer rather than
    // Qt.callLater: it dies with the bar, so a list delegate destroyed before
    // the sync runs (a rebuilt rail) never runs it against a torn-down object.
    Timer {
        id: syncTimer
        interval: 0
        onTriggered: control.syncReserved()
    }
    onOverflowingChanged: syncTimer.restart()
    onFlickChanged: syncTimer.restart()
    on_FlickExtentChanged: syncTimer.restart()
    onContentGapChanged: syncTimer.restart()
    Component.onCompleted: syncReserved()

    // The wheel over a view with more than it shows moves that view alone: what
    // the view leaves of it, as at an end, stops at an area behind it, short of
    // a page beneath. Let by are the sideways wheel, any wheel over a view held
    // still or with nothing to scroll, and a touchpad's scroll that began
    // elsewhere, by which a view may not move. (Neither area has a cursor, or its
    // arrow would show over all the view holds.)

    /// The touchpad's scroll under way began over the view.
    property bool _begunHere: false
    // In front of the view, which may keep the start for itself.
    MouseArea {
        parent: control.flick
        anchors.fill: parent
        z: 1
        enabled: control.vertical
        acceptedButtons: Qt.NoButton
        cursorShape: undefined
        onWheel: function (wheel) {
            wheel.accepted = false
            if (wheel.phase === Qt.ScrollBegin)
                control._begunHere = true
            else if (wheel.phase === Qt.ScrollEnd)
                control._begunHere = false
        }
    }
    MouseArea {
        parent: control.flick
        anchors.fill: parent
        z: -1
        enabled: control.vertical
        acceptedButtons: Qt.NoButton
        cursorShape: undefined
        onWheel: function (wheel) {
            const flick = control.flick
            const scrolls = flick.interactive
                          && flick.contentHeight + flick.topMargin + flick.bottomMargin > flick.height + 0.5
            const sideways = wheel.angleDelta.y === 0 && wheel.pixelDelta.y === 0
            // The start goes on, as the end does: a page beneath needs both.
            const aimedHere = wheel.phase === Qt.NoScrollPhase
                            || (control._begunHere && wheel.phase !== Qt.ScrollBegin)
            wheel.accepted = scrolls && !sideways && aimedHere
        }
    }

    background: Rectangle {
        color: Style.scrollTrack
        visible: control.barShown
    }

    // Qt sizes this item to control.size. Paint a possibly shorter/narrower
    // thumb inside it and remap along the track so a capped handle still
    // travels from start to end - pointer mapping uses visualLen so the
    // handle stays under the cursor.
    contentItem: Item {
        implicitWidth: 6
        implicitHeight: 6
        visible: control.barShown

        Rectangle {
            radius: Style.radius
            color: (barDrag.pressed || barDrag.overThumb) ? Style.scrollThumbHover
                                                          : Style.scrollThumb

            width: control.vertical ? parent.width : control.visualLen
            height: control.vertical ? control.visualLen : parent.height
            x: control.vertical ? 0 : control.thumbStart(parent.width)
            y: control.vertical ? control.thumbStart(parent.height) : 0
        }
    }

    MouseArea {
        id: barDrag
        anchors.fill: parent
        z: 10
        enabled: control.barShown
        hoverEnabled: true
        preventStealing: true

        property real grabOffset: 0
        property bool overThumb: false

        function pointerPos(mouse) {
            return control.vertical ? mouse.y : mouse.x
        }

        function thumbContains(v) {
            const start = control._pad + control.thumbStart(control.trackLen)
            return v >= start && v < start + control.visualLen
        }

        onPressed: function (mouse) {
            const v = pointerPos(mouse)
            grabOffset = thumbContains(v) ? v - control._pad - control.thumbStart(control.trackLen)
                                          : control.visualLen / 2
            control.setPositionFromPointer(v, grabOffset)
        }
        onPositionChanged: function (mouse) {
            overThumb = thumbContains(pointerPos(mouse))
            if (pressed)
                control.setPositionFromPointer(pointerPos(mouse), grabOffset)
        }
        onReleased: function (mouse) {
            overThumb = thumbContains(pointerPos(mouse))
        }
        onCanceled: overThumb = false
        onExited: if (!pressed)
            overThumb = false
        onEntered: overThumb = thumbContains(control.vertical ? mouseY : mouseX)
    }
}
