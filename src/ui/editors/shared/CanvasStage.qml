pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The slide stage's pointer layer: hit-test, marquee, multi-drag/resize, the
// turn handle and snap guides. The stage paints the objects.
Item {
    id: root

    property int canvasWidth: 1920
    property int canvasHeight: 1080
    property real scaleFactor: 1
    /// Back-to-front ``{id,x,y,width,height,rotation,locked}`` in canvas pixels.
    property var objects: []
    property var selectedIds: []
    /// When set, clicks inside that box are left for the in-place TextEdit.
    property string editingId: ""

    readonly property bool dragging: intern.moved && intern.handle.length > 0
                                     && intern.handle !== "pending"
                                     && intern.handle !== "marquee"
    readonly property string handle: intern.handle
    readonly property var previewRects: intern.previewRects
    /// ``previewRects`` by object id.
    readonly property var previewById: intern.previewById
    /// The rects of the objects selected, a drag's while there is one.
    readonly property var selectedRects: root.selectedIds.map(id => root.rectOf(id)).filter(r => r)
    /// Where the eight handles of a selection of two or more go, in stage
    /// pixels (``{x, y, w, h}``); null while there are none to show.
    readonly property var handleBox: {
        const rects = root.selectedRects
        if (intern.handle === "marquee" || intern.handle === "turn" || root.editingId.length
                || rects.length < 2)
            return null
        const u = tools.unionBounds(rects)
        const sc = root.scaleFactor
        return { x: u.x * sc, y: u.y * sc, w: u.width * sc, h: u.height * sc }
    }

    /// The turn handle and its stem, in stage pixels (``{x, y, fromX, fromY}``);
    /// null while there is none to show, as in any drag.
    readonly property var turnAt: {
        const r = root.handleRect()
        if (!r || root.editingId.length || root.selectionLocked()
                || (intern.handle.length && intern.handle !== "pending"))
            return null
        return tools.turnHandle(r, root.scaleFactor)
    }

    signal interactionBegan()
    signal selected(string objectId, bool additive)
    signal marqueeSelected(var ids, bool additive)
    signal cleared()
    signal committedSet(var geometries)
    signal doubleClicked(string objectId)
    signal dragFinished(bool moved)

    CanvasInteract {
        id: tools
        canvasWidth: root.canvasWidth
        canvasHeight: root.canvasHeight
        objects: root.objects
    }

    QtObject {
        id: intern
        property string handle: ""
        property real startMx: 0
        property real startMy: 0
        property var startRects: []
        property bool moved: false
        property var previewRects: []
        property var previewById: ({})
        property real snapV: -1
        property real snapH: -1
        property bool additive: false
        property real marqueeX1: 0
        property real marqueeY1: 0
        property real marqueeX2: 0
        property real marqueeY2: 0
        readonly property real slop: 3
        /// How near the turn handle's middle a press takes it.
        readonly property real turnHit: 10
        /// The angle a turn has come to, and where its pointer is.
        property real turnAngle: 0
        property point turnPointer: Qt.point(0, 0)
    }

    function rectOf(objectId) {
        return intern.previewById[objectId] || root.objects.find(o => o.id === objectId) || null
    }

    function selectionLocked() {
        return root.selectedRects.some(r => r.locked)
    }

    /// The rect the selection's handles are on: the one object's, or the box
    /// round several; null with none selected.
    function handleRect() {
        const rects = root.selectedRects
        return rects.length > 1 ? tools.unionBounds(rects) : rects[0] || null
    }

    /// Whether the turn handle ``at`` is under a point of the stage.
    function onTurnHandle(at, x, y): bool {
        return !!at && Math.hypot(x - at.x, y - at.y) <= intern.turnHit
    }

    function additiveFrom(mouse) {
        return !!(mouse.modifiers & (Qt.ShiftModifier | Qt.ControlModifier))
    }

    function publishPreview(rects) {
        const byId = {}
        for (const r of rects)
            byId[r.id] = r
        intern.previewById = byId
        intern.previewRects = rects
    }

    function finish() {
        const rects = intern.previewRects
        const moved = intern.moved
        const marquee = intern.handle === "marquee"
        intern.handle = ""
        intern.startRects = []
        intern.moved = false
        intern.snapV = -1
        intern.snapH = -1
        intern.previewRects = []
        intern.previewById = {}
        if (marquee && moved) {
            const ids = tools.hitMarquee(intern.marqueeX1, intern.marqueeY1,
                                         intern.marqueeX2 - intern.marqueeX1,
                                         intern.marqueeY2 - intern.marqueeY1)
            root.marqueeSelected(ids, intern.additive)
        } else if (marquee) {
            if (!intern.additive)
                root.cleared()
        } else if (moved) {
            root.committedSet(rects)
        }
        root.dragFinished(moved)
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        z: root.editingId.length ? 1 : 10
        cursorShape: {
            if (intern.handle === "marquee")
                return Qt.CrossCursor
            if (intern.handle === "turn")
                return Qt.ClosedHandCursor
            if (intern.handle.length)
                return tools.cursorFor(intern.handle, root.handleRect()?.rotation ?? 0)
            if (root.editingId.length)
                return Qt.ArrowCursor
            const r = root.handleRect()
            if (r) {
                const sc = root.scaleFactor
                const h = tools.hitHandle(mouseX, mouseY, r, sc)
                if (!h.length && root.onTurnHandle(root.turnAt, mouseX, mouseY))
                    return tools.cursorFor("turn", 0)
                // Off its handles, one object alone is moved.
                if (h.length || (root.selectedIds.length === 1
                                 && tools.pointInRect(mouseX / sc, mouseY / sc, r)))
                    return root.selectionLocked() ? Qt.ForbiddenCursor
                                                  : tools.cursorFor(h.length ? h : "move", r.rotation)
            }
            return Qt.ArrowCursor
        }
        onPressed: function (mouse) {
            const sc = root.scaleFactor
            const cx = mouse.x / sc
            const cy = mouse.y / sc
            if (root.editingId.length) {
                const er = root.rectOf(root.editingId)
                if (er && tools.pointInRect(cx, cy, er))
                    return
            }
            const turnAt = root.turnAt
            root.interactionBegan()
            intern.additive = root.additiveFrom(mouse)
            intern.startMx = mouse.x
            intern.startMy = mouse.y

            // Adding to several selected, a press on a resize handle is for the
            // object under it.
            const r = intern.additive && root.selectedIds.length > 1 ? null : root.handleRect()
            const h = r ? tools.hitHandle(mouse.x, mouse.y, r, sc) : ""
            if (h.length) {
                intern.handle = h
                intern.startRects = root.selectedRects
                return
            }
            if (root.onTurnHandle(turnAt, mouse.x, mouse.y)) {
                intern.startRects = root.selectedRects
                intern.handle = "turn"
                return
            }

            const hitId = tools.hitObject(cx, cy)
            if (hitId.length) {
                if (intern.additive) {
                    root.selected(hitId, true)
                    return
                }
                if (!root.selectedIds.includes(hitId))
                    root.selected(hitId, false)
                intern.handle = "pending"
                intern.startRects = root.selectedRects
                return
            }

            intern.handle = "marquee"
            intern.marqueeX1 = cx
            intern.marqueeY1 = cy
            intern.marqueeX2 = cx
            intern.marqueeY2 = cy
        }
        onPositionChanged: function (mouse) {
            if (!pressed)
                return
            const sc = root.scaleFactor
            const far = Math.abs(mouse.x - intern.startMx) >= intern.slop
                        || Math.abs(mouse.y - intern.startMy) >= intern.slop
            if (intern.handle === "marquee") {
                intern.marqueeX2 = mouse.x / sc
                intern.marqueeY2 = mouse.y / sc
                if (far)
                    intern.moved = true
                return
            }
            if (!intern.startRects.length)
                return
            if (intern.handle === "turn") {
                if (!far && !intern.moved)
                    return
                const turned = tools.turned(intern.startRects,
                                            Qt.point(intern.startMx / sc, intern.startMy / sc),
                                            Qt.point(mouse.x / sc, mouse.y / sc),
                                            !!(mouse.modifiers & Qt.ShiftModifier),
                                            !(mouse.modifiers & Qt.ControlModifier))
                intern.turnAngle = turned.angle
                intern.turnPointer = Qt.point(mouse.x, mouse.y)
                intern.moved = true
                root.publishPreview(turned.rects)
                return
            }
            let mode = intern.handle
            if (mode === "pending") {
                if (!far)
                    return
                mode = "move"
                intern.handle = "move"
            }
            const dx = (mouse.x - intern.startMx) / sc
            const dy = (mouse.y - intern.startMy) / sc
            intern.moved = true
            const snapped = tools.dragged(mode, intern.startRects, dx, dy,
                                          !(mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)))
            intern.snapV = snapped.vGuide
            intern.snapH = snapped.hGuide
            root.publishPreview(snapped.rects)
        }
        onReleased: root.finish()
        onCanceled: root.finish()
        onDoubleClicked: function (mouse) {
            // Its second press took hold of a handle, or was in the box being
            // typed in: it opens nothing.
            if ((intern.handle.length && intern.handle !== "pending") || root.editingId.length)
                return
            const sc = root.scaleFactor
            const hitId = tools.hitObject(mouse.x / sc, mouse.y / sc)
            if (hitId.length)
                root.doubleClicked(hitId)
        }
    }

    Rectangle {
        visible: intern.handle === "marquee" && intern.moved
        x: Math.min(intern.marqueeX1, intern.marqueeX2) * root.scaleFactor
        y: Math.min(intern.marqueeY1, intern.marqueeY2) * root.scaleFactor
        width: Math.abs(intern.marqueeX2 - intern.marqueeX1) * root.scaleFactor
        height: Math.abs(intern.marqueeY2 - intern.marqueeY1) * root.scaleFactor
        z: 6
        enabled: false
        color: Style.canvasMarqueeFill
        border.color: Style.canvasGuide
    }

    // The selection's eight handles, made once: a drag moves them.
    Repeater {
        model: 8
        delegate: Rectangle {
            required property int index
            /// Where on the box it sits, as a fraction of its width and height:
            /// the corners and the middle of each side, clockwise from the top left.
            readonly property real dx: [0, 0.5, 1, 1, 1, 0.5, 0, 0][index]
            readonly property real dy: [0, 0, 0, 0.5, 1, 1, 1, 0.5][index]
            readonly property var box: root.handleBox
            visible: box !== null
            width: 7
            height: 7
            z: 8
            enabled: false
            color: Style.handleFill
            border.color: Style.handleEdge
            x: box ? box.x + dx * box.w - width / 2 : 0
            y: box ? box.y + dy * box.h - height / 2 : 0
        }
    }

    // The turn handle, on a stem from the box.
    Rectangle {
        readonly property var at: root.turnAt
        readonly property real run: at ? Math.hypot(at.x - at.fromX, at.y - at.fromY) : 0
        visible: at !== null
        x: at ? (at.x + at.fromX - width) / 2 : 0
        y: at ? (at.y + at.fromY - height) / 2 : 0
        width: 1
        height: run
        rotation: at ? Math.atan2(at.x - at.fromX, at.fromY - at.y) * 180 / Math.PI : 0
        z: 7
        enabled: false
        color: Style.lyricsOutline
    }
    Rectangle {
        objectName: "stageTurnHandle"
        visible: root.turnAt !== null
        x: root.turnAt ? root.turnAt.x - width / 2 : 0
        y: root.turnAt ? root.turnAt.y - height / 2 : 0
        width: 15
        height: 15
        radius: width / 2
        z: 8
        enabled: false
        color: Style.handleFill
        border.color: Style.handleEdge
        Image {
            anchors.centerIn: parent
            width: 9
            height: 9
            sourceSize: Qt.size(width * Screen.devicePixelRatio, height * Screen.devicePixelRatio)
            source: Icons.url("reload", Style.handleEdge)
        }
    }
    // The angle, by the pointer that turns it.
    Rectangle {
        objectName: "stageTurnAngle"
        visible: intern.handle === "turn" && intern.moved
        x: Math.max(0, Math.min(root.width - width, intern.turnPointer.x + 16))
        y: Math.max(0, Math.min(root.height - height, intern.turnPointer.y + 16))
        width: angleText.implicitWidth + 12
        height: angleText.implicitHeight + 6
        radius: Style.radiusSmall
        z: 9
        enabled: false
        color: Style.handleFill
        border.color: Style.handleEdge
        Text {
            id: angleText
            anchors.centerIn: parent
            text: Math.round(intern.turnAngle) + "°"
            textFormat: Text.PlainText
            color: Style.handleEdge
            font.pixelSize: Style.fontSmall
        }
    }

    Rectangle {
        // A guide past the canvas (a sibling's overhanging edge) stays hidden;
        // one exactly on the far edge is pulled inside the clipped stage.
        visible: intern.snapV >= 0 && intern.snapV <= root.canvasWidth
        x: Math.min(intern.snapV * root.scaleFactor, root.width - width)
        width: 1
        height: root.height
        z: 5
        enabled: false
        color: Style.canvasGuide
        opacity: 0.85
    }
    Rectangle {
        visible: intern.snapH >= 0 && intern.snapH <= root.canvasHeight
        y: Math.min(intern.snapH * root.scaleFactor, root.height - height)
        width: root.width
        height: 1
        z: 5
        enabled: false
        color: Style.canvasGuide
        opacity: 0.85
    }
}
