pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide
import "../js/Reorder.js" as Reorder

// The stacks drawn as what they are: screens lying one over the next, seen
// from above and to one side, the front one on top. Each shows the glyphs of
// what it receives along its near edge and has an upright label, a line running from it
// to its left corner. A click on either picks the stack; dragging either up or down moves
// it through the pile, the others making way. While one is picked, those in
// front of it thin out so it is seen whole.
//
// Tab comes to the pile once, to the stack picked; Up, Down, Home and End pick
// the next, the front and the back one.
Flickable {
    id: stage

    required property SettingsStacksState dialog
    /// The stacks, front to back, and the one picked.
    readonly property var rows: stage.dialog.stackRows
    readonly property string pickedId: stage.dialog.shownStackId

    // The slope of a layer: the screen turned by 36 degrees and tipped back by
    // 62, near to how the website draws it. A point (x, y) on it lands at
    // (x * _cos + y * _sin, (y * _cos - x * _sin) * _tip).
    readonly property real _cos: 0.809
    readonly property real _sin: 0.588
    readonly property real _tip: 0.47
    readonly property int maxLayerW: 184
    readonly property real layerW: Math.min(maxLayerW, Math.floor((stage._laidW - stage._labelW - stage._lineW - 24)
                                                             / (_cos + _sin * 9 / 16)))
    readonly property real layerH: layerW * 9 / 16
    /// What a layer takes of the stage, and how far down its left corner is.
    readonly property real _drawnH: _heightOf(layerW)
    function _heightOf(w) {
        return w * (stage._sin + stage._cos * 9 / 16) * stage._tip
    }
    readonly property real _cornerY: layerW * _sin * _tip
    /// What a layer spans, and where its left corner is: room for a label and
    /// its line to the left of it, and a layer with a usual label in the middle.
    readonly property real _drawnW: layerW * _cos + layerH * _sin
    readonly property int _labelW: 150
    readonly property int _lineW: 30
    readonly property real _side: Math.max(_labelW + _lineW + 6, (_laidW - _drawnW) / 2 + 58)
    readonly property int _pad: 8
    /// The glyphs on a layer: as large as lets one that receives every type
    /// show them all.
    readonly property int _glyphGap: 5
    readonly property int _glyph: Math.min(22, Math.floor((layerW - 18) / dialog.stackTypeItems.length) - _glyphGap)

    /// From one layer to the next, however many there are: enough to keep
    /// their labels well apart. A pile too tall for the stage scrolls.
    readonly property int step: 30
    /// The height that shows every stack without scrolling. (Of layers at
    /// their widest: the page takes its height from this, and its width, less
    /// a scrollbar, from its height.)
    readonly property real wholeH: Math.ceil(_heightOf(maxLayerW) + step * Math.max(0, rows.length - 1)
                                             + 2 * _pad)
    readonly property real _pileH: _drawnH + step * Math.max(0, rows.length - 1)
    readonly property real _top: Math.max(_pad, (_laidH - _pileH) / 2)

    /// The size the layers are laid out for. They glide as the stacks change,
    /// but not as the page is given its size, when they are simply there.
    property real _laidW: 0
    property real _laidH: 0
    property bool _glides: false
    function lay() {
        stage._glides = false
        stage._laidW = stage.width
        stage._laidH = stage.height
        stage._glides = true
    }
    onWidthChanged: stage.lay()
    onHeightChanged: stage.lay()

    // --- the drag ---
    /// The stack held, and how far from its place; "" for none.
    property string dragId: ""
    property real dragBy: 0
    /// The stack that follows the pointer at once; the others glide.
    property string _stiffId: ""
    /// The pointer's height in the view, for scrolling at its ends.
    property real _pointerY: 0
    readonly property int _dragFrom: stage.dragId.length ? stage.placeOf(stage.dragId) : -1
    /// The place it would drop into.
    readonly property int _dragTo: stage._dragFrom < 0 ? -1
        : Math.max(0, Math.min(stage.rows.length - 1,
                               Math.round(stage._dragFrom + stage.dragBy / stage.step)))

    function placeOf(id) {
        return stage.rows.findIndex(row => row.id === id)
    }
    /// Where stack ``id`` is drawn, front to back: its place, or while
    /// another is dragged past it, the one it makes way to.
    function drawnPlace(id) {
        const at = stage.placeOf(id)
        return stage._dragTo < 0 ? at : Reorder.indexAfterMove(at, stage._dragFrom, stage._dragTo)
    }
    function drawnY(id) {
        if (id !== stage.dragId || stage._dragFrom < 0)
            return stage._top + stage.drawnPlace(id) * stage.step
        const last = (stage.rows.length - 1) * stage.step
        const at = stage._dragFrom * stage.step + stage.dragBy
        return stage._top + Math.max(-stage._pad / 2, Math.min(last + stage._pad / 2, at))
    }
    function lift(id) {
        stage._stiffId = id
        stage.dragId = id
    }
    function letGo() {
        stage._stiffId = ""
        stage.dragId = ""
        stage.dragBy = 0
    }
    function drop() {
        const id = stage.dragId
        const from = stage._dragFrom
        const to = stage._dragTo
        if (from >= 0 && to >= 0 && to !== from) {
            stage.dialog.moveStackTo(id, to)
            // Its place is another now: held where it was let go, to glide
            // into it from there.
            stage.dragBy -= (stage.placeOf(id) - from) * stage.step
        }
        stage.letGo()
    }
    // Held near an end of a pile longer than the stage, it scrolls.
    Timer {
        interval: 16
        repeat: true
        running: stage.dragId.length > 0 && stage.contentHeight > stage.height
        onTriggered: {
            const edge = 36
            const by = stage._pointerY < edge ? -5 : stage._pointerY > stage.height - edge ? 5 : 0
            const to = Math.max(0, Math.min(stage.contentHeight - stage.height, stage.contentY + by))
            const went = to - stage.contentY
            stage.contentY = to
            stage.dragBy += went
        }
    }

    /// Pick the stack at ``place``, and bring it into sight.
    function pickAt(place) {
        if (place < 0 || place >= stage.rows.length)
            return
        const id = stage.rows[place].id
        stage.dialog.selectStack(id)
        stage.show(id)
    }
    /// Scroll so all of stack ``id`` is in sight.
    function show(id) {
        const y = stage._top + stage.placeOf(id) * stage.step
        const top = y - stage._pad
        const bottom = y + stage._drawnH + stage._pad
        const most = Math.max(0, stage.contentHeight - stage.height)
        if (top < stage.contentY)
            stage.contentY = Math.max(0, top)
        else if (bottom > stage.contentY + stage.height)
            stage.contentY = Math.min(most, bottom - stage.height)
    }

    // One entry per stack, kept while the stack is: a stack changed or moved
    // is then the same layer changed or moved, never one made again.
    ListModel { id: layers }
    function syncLayers() {
        for (let i = layers.count - 1; i >= 0; --i) {
            if (stage.placeOf(layers.get(i).stackId) < 0)
                layers.remove(i)
        }
        const had = new Set()
        for (let i = 0; i < layers.count; ++i)
            had.add(layers.get(i).stackId)
        for (const row of stage.rows) {
            if (!had.has(row.id))
                layers.append({ stackId: row.id })
        }
    }
    onRowsChanged: stage.syncLayers()
    Component.onCompleted: stage.syncLayers()

    contentWidth: width
    contentHeight: Math.max(height, _pileH + 2 * _pad)
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    interactive: contentHeight > height && !dragId.length
    ScrollBar.vertical: AppScrollBar {
        stickyGutter: false
    }

    // The gesture on a layer or its label.
    component Grip: MouseArea {
        id: grip
        required property string stackId
        property real _pressY: 0
        readonly property bool dragging: grip.pressed && stage.dragId === grip.stackId

        hoverEnabled: true
        preventStealing: true
        cursorShape: grip.dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor
        onPressed: function (mouse) {
            grip._pressY = grip.mapToItem(stage.contentItem, mouse.x, mouse.y).y
            stage.dialog.selectStack(grip.stackId)
        }
        onPositionChanged: function (mouse) {
            if (!grip.pressed || stage.rows.length < 2)
                return
            const by = grip.mapToItem(stage.contentItem, mouse.x, mouse.y).y - grip._pressY
            if (!grip.dragging && Math.abs(by) > Style.dragStart)
                stage.lift(grip.stackId)
            if (grip.dragging) {
                stage._pointerY = grip.mapToItem(stage, mouse.x, mouse.y).y
                stage.dragBy = by
            }
        }
        onReleased: {
            if (stage.dragId === grip.stackId)
                stage.drop()
        }
        onCanceled: stage.letGo()
    }

    // The layers, the back one first.
    Repeater {
        model: layers
        delegate: Item {
            id: sheet
            required property string stackId
            readonly property int place: stage.placeOf(sheet.stackId)
            readonly property bool isPicked: stage.pickedId === sheet.stackId
            /// In front of the one picked: thinned, to see it through.
            readonly property bool over: sheet.place < stage.placeOf(stage.pickedId)
            readonly property color tint: stage.dialog.stackColor(sheet.stackId)

            x: stage._side
            y: stage.drawnY(sheet.stackId)
            z: stage.rows.length - stage.drawnPlace(sheet.stackId)
            visible: sheet.place >= 0

            Behavior on y {
                enabled: stage._glides && stage._stiffId !== sheet.stackId
                NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
            }

            // The screen, lying down.
            Rectangle {
                id: face
                width: stage.layerW
                height: stage.layerH
                radius: 6
                antialiasing: true
                color: Style.stackLayerFace(sheet.tint, sheet.isPicked, grip.containsMouse)
                opacity: sheet.over ? 0.6 : 1
                border.width: sheet.isPicked ? 2 : 1
                border.color: Style.stackLayerEdge(sheet.tint, sheet.isPicked || grip.containsMouse)
                transform: Matrix4x4 {
                    matrix: Qt.matrix4x4(stage._cos, stage._sin, 0, 0,
                                         -stage._sin * stage._tip, stage._cos * stage._tip, 0, stage._cornerY,
                                         0, 0, 1, 0,
                                         0, 0, 0, 1)
                }
                Behavior on opacity { NumberAnimation { duration: 120 } }

                // What it receives, along its near edge.
                Row {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 9
                    spacing: stage._glyphGap
                    Repeater {
                        model: stage.dialog.receivedGlyphs(sheet.stackId)
                        delegate: Image {
                            required property string modelData
                            width: stage._glyph
                            height: stage._glyph
                            smooth: true
                            source: Icons.url(modelData, sheet.isPicked ? Style.textStrong : Style.textBright, 2)
                            sourceSize: Qt.size(40, 40)
                        }
                    }
                }
                Grip {
                    id: grip
                    anchors.fill: parent
                    stackId: sheet.stackId
                }
            }
        }
    }

    // Their labels, over them all.
    Repeater {
        model: layers
        delegate: Rectangle {
            id: tag
            required property string stackId
            readonly property int place: stage.placeOf(tag.stackId)
            readonly property var row: tag.place >= 0 ? stage.rows[tag.place] : null
            readonly property bool isPicked: stage.pickedId === tag.stackId
            readonly property color tint: stage.dialog.stackColor(tag.stackId)

            objectName: "stackLabel"
            x: stage._side - stage._lineW - width
            y: stage.drawnY(tag.stackId) + stage._cornerY - height / 2
            z: 1000 + (stage.dragId === tag.stackId ? 1 : 0)
            visible: !!tag.row
            width: Math.min(stage._labelW, words.implicitWidth + 18)
            height: 22
            radius: Style.radiusSmall
            color: tag.isPicked ? tag.tint : Style.stackLabelFace
            border.color: tag.isPicked ? tag.tint : Style.stackLayerEdge(tag.tint, tagGrip.containsMouse)

            Accessible.role: Accessible.ListItem
            Accessible.name: tag.row ? tag.row.name : ""
            Accessible.description: qsTr("%1 of %2, front to back").arg(tag.place + 1).arg(stage.rows.length)
            Accessible.selectable: true
            Accessible.selected: tag.isPicked
            Accessible.focusable: tag.activeFocusOnTab
            Accessible.onPressAction: stage.pickAt(tag.place)

            // (One that has the keys stays a stop until they leave it.)
            activeFocusOnTab: (tag.isPicked || tag.activeFocus) && Modals.tabReaches(tag)
            Keys.forwardTo: [ring]
            Keys.onPressed: function (event) {
                const to = event.key === Qt.Key_Up ? tag.place - 1
                         : event.key === Qt.Key_Down ? tag.place + 1
                         : event.key === Qt.Key_Home ? 0
                         : event.key === Qt.Key_End ? stage.rows.length - 1 : NaN
                if (isNaN(to) || event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
                    return
                event.accepted = true
                stage.pickAt(to)
            }
            // The keys go with the pick, from label to label.
            onIsPickedChanged: {
                if (tag.isPicked && stage._keysOnLabel)
                    tag.forceActiveFocus(Qt.TabFocusReason)
            }

            FocusRing {
                id: ring
                anchors.margins: -3
                spaceOnly: true
                onPressed: stage.pickAt(tag.place)
            }

            Behavior on y {
                enabled: stage._glides && stage._stiffId !== tag.stackId
                NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
            }

            // To its layer's corner, which is rounded: the line ends on it.
            Rectangle {
                x: tag.width
                anchors.verticalCenter: parent.verticalCenter
                width: stage._lineW + 4
                height: 1
                color: tag.border.color
                Rectangle {
                    anchors.horizontalCenter: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 5
                    height: 5
                    radius: 2.5
                    color: tag.tint
                }
            }
            Row {
                id: words
                readonly property color ink: tag.isPicked ? Style.stackLabelInk : Style.textBright
                x: 9
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                Image {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 13
                    height: 13
                    source: tag.row ? Icons.url(tag.row.icon, tag.isPicked ? words.ink : tag.tint, 2.2) : ""
                    sourceSize: Qt.size(13, 13)
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, 113)
                    text: tag.row ? tag.row.name : ""
                    textFormat: Text.PlainText
                    color: words.ink
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
            }
            Grip {
                id: tagGrip
                anchors.fill: parent
                stackId: tag.stackId
            }
        }
    }

    /// The keys are on a stack's label.
    readonly property bool _keysOnLabel: {
        const at = stage.Window.activeFocusItem
        return !!at && at.objectName === "stackLabel"
    }
}
