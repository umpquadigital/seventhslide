pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The slide stage's pointer layer: hit-test, marquee, multi-drag/resize and
// snap guides. The stage paints the objects.
Item {
    id: root

    property int canvasWidth: 1920
    property int canvasHeight: 1080
    property real scaleFactor: 1
    /// Back-to-front ``{id,x,y,w,h,rotation,locked}`` in canvas pixels.
    property var objects: []
    /// The ids of the objects selected.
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
    /// Where the eight handles of a selection of two or more go, in stage
    /// pixels (``{x, y, w, h}``); null while there are none to show.
    readonly property var handleBox: {
        if (intern.handle === "marquee" || root.editingId.length)
            return null
        if (root.selectedIds.length < 2)
            return null
        const u = root.unionHandleRect()
        if (!u)
            return null
        const sc = root.stageScale()
        return { x: u.x * sc, y: u.y * sc, w: u.w * sc, h: u.h * sc }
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
    }

    function rectOf(objectId) {
        return intern.previewById[objectId] || root.objects.find(o => o.id === objectId) || null
    }

    function selectedRects() {
        const ids = root.selectedIds
        const out = []
        for (let i = 0; i < ids.length; ++i) {
            const r = root.rectOf(ids[i])
            if (r)
                out.push(Object.assign({}, r))
        }
        return out
    }

    function selectionLocked() {
        return root.selectedRects().some(r => r.locked)
    }

    function unionHandleRect() {
        const rects = root.selectedRects()
        if (rects.length < 2)
            return null
        return tools.unionBounds(rects)
    }

    function stageScale() {
        return root.scaleFactor > 0 ? root.scaleFactor : 1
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
        const additive = intern.additive
        const mx1 = intern.marqueeX1
        const my1 = intern.marqueeY1
        const mx2 = intern.marqueeX2
        const my2 = intern.marqueeY2
        intern.handle = ""
        intern.startRects = []
        intern.moved = false
        intern.snapV = -1
        intern.snapH = -1
        intern.previewRects = []
        intern.previewById = {}
        intern.additive = false
        if (marquee) {
            if (!moved) {
                if (!additive)
                    root.cleared()
            } else {
                const ids = tools.hitMarquee(mx1, my1, mx2 - mx1, my2 - my1)
                root.marqueeSelected(ids, additive)
            }
            root.dragFinished(moved)
            return
        }
        if (moved && rects.length)
            root.committedSet(rects)
        root.dragFinished(moved)
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        preventStealing: true
        z: root.editingId.length ? 1 : 10
        cursorShape: {
            if (intern.handle === "marquee")
                return Qt.CrossCursor
            if (intern.handle.length)
                return tools.cursorFor(intern.handle)
            if (root.editingId.length)
                return Qt.ArrowCursor
            const sc = root.stageScale()
            const ids = root.selectedIds
            if (ids.length > 1) {
                const u = root.unionHandleRect()
                if (u) {
                    const h = tools.hitHandle(mouseX, mouseY, u, sc)
                    if (h.length)
                        return root.selectionLocked() ? Qt.ForbiddenCursor : tools.cursorFor(h)
                }
            } else if (ids.length === 1) {
                const r = root.rectOf(ids[0])
                if (r) {
                    const h = tools.hitHandle(mouseX, mouseY, r, sc)
                    if (h.length)
                        return r.locked ? Qt.ForbiddenCursor : tools.cursorFor(h)
                    if (tools.pointInRect(mouseX / sc, mouseY / sc, r))
                        return r.locked ? Qt.ForbiddenCursor : Qt.SizeAllCursor
                }
            }
            return Qt.ArrowCursor
        }
        onPressed: function (mouse) {
            const sc = root.stageScale()
            const cx = mouse.x / sc
            const cy = mouse.y / sc
            if (root.editingId.length) {
                const er = root.rectOf(root.editingId)
                if (er && tools.pointInRect(cx, cy, er))
                    return
            }
            root.interactionBegan()
            intern.additive = root.additiveFrom(mouse)
            intern.startMx = mouse.x
            intern.startMy = mouse.y
            intern.moved = false
            intern.previewRects = []
            intern.previewById = {}
            intern.snapV = -1
            intern.snapH = -1

            const ids = root.selectedIds
            if (ids.length > 1 && !intern.additive) {
                const u = root.unionHandleRect()
                if (u) {
                    const h = tools.hitHandle(mouse.x, mouse.y, u, sc)
                    if (h.length) {
                        intern.handle = h
                        intern.startRects = root.selectedRects()
                        return
                    }
                }
            } else if (ids.length === 1) {
                const r = root.rectOf(ids[0])
                if (r) {
                    const h = tools.hitHandle(mouse.x, mouse.y, r, sc)
                    if (h.length) {
                        intern.handle = h
                        intern.startRects = [Object.assign({}, r)]
                        return
                    }
                }
            }

            const hitId = tools.hitObject(cx, cy)
            if (hitId.length) {
                if (intern.additive) {
                    intern.handle = ""
                    intern.startRects = []
                    root.selected(hitId, true)
                    return
                }
                if (!root.selectedIds.includes(hitId))
                    root.selected(hitId, false)
                intern.handle = "pending"
                intern.startRects = root.selectedRects()
                if (!intern.startRects.length) {
                    const r = root.rectOf(hitId)
                    intern.startRects = r ? [Object.assign({ id: hitId }, r)] : []
                }
                return
            }

            intern.handle = "marquee"
            intern.marqueeX1 = cx
            intern.marqueeY1 = cy
            intern.marqueeX2 = cx
            intern.marqueeY2 = cy
            intern.startRects = []
        }
        onPositionChanged: function (mouse) {
            if (!pressed)
                return
            const sc = root.stageScale()
            if (intern.handle === "marquee") {
                intern.marqueeX2 = mouse.x / sc
                intern.marqueeY2 = mouse.y / sc
                if (Math.abs(mouse.x - intern.startMx) >= intern.slop
                        || Math.abs(mouse.y - intern.startMy) >= intern.slop)
                    intern.moved = true
                return
            }
            if (!intern.startRects || !intern.startRects.length)
                return
            let mode = intern.handle
            if (mode === "pending") {
                if (Math.abs(mouse.x - intern.startMx) < intern.slop
                        && Math.abs(mouse.y - intern.startMy) < intern.slop)
                    return
                mode = "move"
                intern.handle = "move"
            }
            const dx = (mouse.x - intern.startMx) / sc
            const dy = (mouse.y - intern.startMy) / sc
            intern.moved = true
            const next = tools.geometryFromDragMany(mode, intern.startRects, dx, dy)
            const snapped = tools.snapGeometryMany(
                        next, mode, intern.startRects.map(r => r.id),
                        !(mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)))
            intern.snapV = snapped.vGuide
            intern.snapH = snapped.hGuide
            root.publishPreview(snapped.rects)
        }
        onReleased: root.finish()
        onCanceled: root.finish()
        onDoubleClicked: function (mouse) {
            const sc = root.stageScale()
            const hitId = tools.hitObject(mouse.x / sc, mouse.y / sc)
            if (!hitId.length)
                return
            const r = root.rectOf(hitId)
            if (!r)
                return
            const inset = 10  // the chrome: a double-click on a handle is not one on the box
            const sx = r.x * sc
            const sy = r.y * sc
            const sw = r.w * sc
            const sh = r.h * sc
            if (mouse.x - sx < inset || sx + sw - mouse.x < inset
                    || mouse.y - sy < inset || sy + sh - mouse.y < inset)
                return
            root.doubleClicked(hitId)
        }
    }

    Rectangle {
        visible: intern.handle === "marquee" && intern.moved
        x: Math.min(intern.marqueeX1, intern.marqueeX2) * root.stageScale()
        y: Math.min(intern.marqueeY1, intern.marqueeY2) * root.stageScale()
        width: Math.abs(intern.marqueeX2 - intern.marqueeX1) * root.stageScale()
        height: Math.abs(intern.marqueeY2 - intern.marqueeY1) * root.stageScale()
        z: 6
        enabled: false
        color: Style.canvasMarqueeFill
        border.color: Style.canvasGuide
        border.width: 1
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
            border.width: 1
            x: box ? box.x + dx * box.w - width / 2 : 0
            y: box ? box.y + dy * box.h - height / 2 : 0
        }
    }

    Rectangle {
        // A guide past the canvas (a sibling's overhanging edge) stays hidden;
        // one exactly on the far edge is pulled inside the clipped stage.
        visible: intern.snapV >= 0 && intern.snapV <= root.canvasWidth
        x: Math.min(intern.snapV * root.stageScale(), root.width - width)
        y: 0
        width: 1
        height: root.height
        z: 5
        enabled: false
        color: Style.canvasGuide
        opacity: 0.85
    }
    Rectangle {
        visible: intern.snapH >= 0 && intern.snapH <= root.canvasHeight
        x: 0
        y: Math.min(intern.snapH * root.stageScale(), root.height - height)
        width: root.width
        height: 1
        z: 5
        enabled: false
        color: Style.canvasGuide
        opacity: 0.85
    }
}
