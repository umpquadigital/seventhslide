pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A picture of the output with the part a destination shows of it, for
// DestinationPartRows. A grid's squares are numbered along each row, and one is
// picked with a click or the arrow keys; where they overlap is hatched. It is
// as wide as its place, or as ``maxHeight`` lets it be.
Item {
    id: map

    /// The destination's ``part`` (output_part_row).
    required property var part
    /// The output's width over its height.
    required property real shape
    readonly property int maxHeight: 190

    readonly property bool grid: map.part?.shows === "grid"
    readonly property int columns: map.part?.columns ?? 1
    readonly property int rows: map.part?.rows ?? 1
    /// A square's size, and what it shares with a neighbour, as fractions of
    /// the output.
    readonly property real cellWidth: map.part?.cellWidth ?? 1
    readonly property real cellHeight: map.part?.cellHeight ?? 1
    readonly property real overlapX: map.part?.overlapX ?? 0
    readonly property real overlapY: map.part?.overlapY ?? 0
    readonly property int current: map.grid ? map.part.row * map.columns + map.part.column : -1
    /// The numbers' size: as large as a square has room for, and none when
    /// that is too small to read.
    readonly property int numberSize: {
        const digits = String(map.columns * map.rows).length
        const fits = Math.min(Style.fontBody, face.height / map.rows - 3,
                              (face.width / map.columns - 3) / (digits * 0.6))
        return fits < 7 ? 0 : Math.floor(fits)
    }

    /// Square ``column``, ``row`` (from 0) was picked.
    signal picked(int column, int row)

    function pick(index) {
        if (index !== map.current)
            map.picked(index % map.columns, Math.floor(index / map.columns))
    }

    function _step(event, across, down) {
        event.accepted = ring.shown
        if (!ring.shown)
            return
        const column = map.part.column + across
        const row = map.part.row + down
        if (column >= 0 && column < map.columns && row >= 0 && row < map.rows)
            map.picked(column, row)
    }

    implicitHeight: face.height

    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("Part shown")
    Accessible.description: map.grid ? String(map.current + 1) : ""
    Accessible.focusable: map.activeFocusOnTab
    activeFocusOnTab: map.grid && Modals.tabReaches(map)
    Keys.onLeftPressed: function (event) { map._step(event, -1, 0) }
    Keys.onRightPressed: function (event) { map._step(event, 1, 0) }
    Keys.onUpPressed: function (event) { map._step(event, 0, -1) }
    Keys.onDownPressed: function (event) { map._step(event, 0, 1) }

    FocusRing {
        id: ring
        anchors.fill: face
        anchors.margins: -4
    }

    Rectangle {
        id: face
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.round(Math.max(40, Math.min(map.width, map.maxHeight * map.shape)))
        height: Math.round(Math.max(40, Math.min(map.maxHeight, map.width / map.shape)))
        color: Style.wellBg
        border.color: Style.controlEdgeHover

        Repeater {
            model: map.grid ? map.columns * map.rows : 0
            delegate: Part {
                id: square
                required property int index
                readonly property int column: square.index % map.columns
                readonly property int row: Math.floor(square.index / map.columns)
                readonly property bool hovered: area.containsMouse && area.over === square.index

                fromX: square.column * (map.cellWidth - map.overlapX)
                fromY: square.row * (map.cellHeight - map.overlapY)
                spanX: map.cellWidth
                spanY: map.cellHeight
                shown: square.index === map.current

                Accessible.role: Accessible.RadioButton
                Accessible.name: String(square.index + 1)
                Accessible.checkable: true
                Accessible.checked: square.shown
                Accessible.focusable: false
                Accessible.onPressAction: map.pick(square.index)
                Accessible.onToggleAction: map.pick(square.index)

                // In the middle of what no neighbour overlaps.
                Text {
                    readonly property real lapX: map.overlapX * face.width
                    readonly property real lapY: map.overlapY * face.height
                    anchors.fill: parent
                    anchors.leftMargin: square.column > 0 ? lapX : 0
                    anchors.rightMargin: square.column < map.columns - 1 ? lapX : 0
                    anchors.topMargin: square.row > 0 ? lapY : 0
                    anchors.bottomMargin: square.row < map.rows - 1 ? lapY : 0
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    visible: map.numberSize > 0
                    text: square.index + 1
                    color: square.shown ? Style.textStrong : square.hovered ? Style.text : Style.textCaption
                    font.pixelSize: Math.max(1, map.numberSize)
                }
                HintTip {
                    text: String(square.index + 1)
                    shown: square.hovered && map.numberSize === 0
                    down: area.pressed
                }
            }
        }

        // The part placed by hand.
        Part {
            visible: map.part?.shows === "custom"
            fromX: map.part?.x ?? 0
            fromY: map.part?.y ?? 0
            spanX: map.part?.width ?? 1
            spanY: map.part?.height ?? 1
            shown: true
        }

        Canvas {
            id: laps
            readonly property var lapped: map.part
            anchors.fill: parent
            z: 2
            visible: map.grid && (map.overlapX > 0 || map.overlapY > 0)
            onLappedChanged: laps.requestPaint()
            onVisibleChanged: laps.requestPaint()
            onPaint: {
                const ctx = laps.getContext("2d")
                ctx.reset()
                if (!laps.visible)
                    return
                ctx.beginPath()
                for (let c = 1; c < map.columns; ++c)
                    ctx.rect(c * (map.cellWidth - map.overlapX) * width, 0, map.overlapX * width, height)
                for (let r = 1; r < map.rows; ++r)
                    ctx.rect(0, r * (map.cellHeight - map.overlapY) * height, width, map.overlapY * height)
                ctx.clip()
                ctx.strokeStyle = Style.textCaption
                ctx.lineWidth = 1
                ctx.beginPath()
                for (let x = -height; x < width; x += 5) {
                    ctx.moveTo(x, height)
                    ctx.lineTo(x + height, 0)
                }
                ctx.stroke()
            }
        }

        // One for every square: a number typed is taken as this is pressed,
        // which can make the squares anew.
        ClickArea {
            id: area
            /// The square under the pointer.
            readonly property int over: area.squareAt(area.mouseX, area.mouseY)
            /// The one pressed; none once a number just typed changed the grid.
            property int held: -1

            function squareAt(x, y) {
                const place = (at, size, count) => Math.max(0, Math.min(count - 1, Math.floor(at / size * count)))
                return place(y, height, map.rows) * map.columns + place(x, width, map.columns)
            }

            enabled: map.grid
            onPressed: function (mouse) {
                const at = area.squareAt(mouse.x, mouse.y)
                const columns = map.columns
                const rows = map.rows
                area.forceActiveFocus()
                area.held = columns === map.columns && rows === map.rows ? at : -1
            }
            onClicked: {
                if (area.held >= 0)
                    map.pick(area.held)
            }
        }
    }

    /// A part of the output, placed by fractions of it; its edges meet its
    /// neighbours'.
    component Part: Rectangle {
        id: part
        property real fromX: 0
        property real fromY: 0
        property real spanX: 1
        property real spanY: 1
        /// It is what the destination shows.
        property bool shown: false

        x: Math.round(part.fromX * (face.width - 1))
        y: Math.round(part.fromY * (face.height - 1))
        width: Math.round((part.fromX + part.spanX) * (face.width - 1)) - part.x + 1
        height: Math.round((part.fromY + part.spanY) * (face.height - 1)) - part.y + 1
        z: part.shown ? 1 : 0
        color: part.shown ? Qt.alpha(Style.accent, 0.4) : "transparent"
        border.color: part.shown ? Style.focusEdge : Style.controlEdgeHover
    }
}
