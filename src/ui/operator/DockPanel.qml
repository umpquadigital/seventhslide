import QtQuick
import SeventhSlide

// One panel of the operator window (Service, Library, Outputs, Audio Mixer,
// Timers): its title bar and the panel itself below it, placed where its
// DockArea says. A click on the bar collapses the panel to it, or opens it
// again; collapsed beside other panels (in a row), the bar stands on end as a
// strip, its title running down it. Hidden, the panel is not shown at all.
//
// In Edit Mode the panel is outlined and moves by its title bar: drag the bar
// to any side of another panel or the Controller, or to an edge of the
// window.
Item {
    id: panel

    required property DockArea area
    /// The panel's id in DockLayout ("service", "library", "outputs", "mixer",
    /// "timers").
    required property string dockId
    property string title: ""
    default property alias content: body.data

    readonly property var place: panel.area.geometry.places[panel.dockId] ?? null
    readonly property bool editing: panel.area.layout.editMode
    readonly property bool collapsed: panel.area.layout.collapsed.indexOf(panel.dockId) >= 0
    /// Collapsed in a row: the bar turned to run down the panel's height.
    readonly property bool strip: !!panel.place && panel.place.strip

    visible: panel.place !== null
    x: panel.place ? panel.place.x : 0
    y: panel.place ? panel.place.y : 0
    width: panel.place ? panel.place.width : 0
    height: panel.place ? panel.place.height : 0
    opacity: panel.area.dragId === panel.dockId ? 0.35 : 1
    clip: true

    Rectangle {
        anchors.fill: parent
        color: Style.panelBg
    }

    Rectangle {
        id: header
        objectName: "dockTitleBar"
        // As a strip, turned a quarter clockwise about its top left corner and
        // moved back over the panel: it reads top to bottom.
        x: panel.strip ? panel.width : 0
        width: panel.strip ? panel.height : panel.width
        rotation: panel.strip ? 90 : 0
        transformOrigin: Item.TopLeft
        height: Style.dockHeaderH
        color: titleArea.containsMouse ? Style.dockHeaderHover : Style.dockHeaderBg

        // Ruled off from what is under it.
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Style.border
        }

        Text {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: panel.title
            color: Style.textBright
            font.pixelSize: Style.fontUi
            font.bold: true
            elide: Text.ElideRight
        }

        // A click collapses or opens the panel; in Edit Mode a drag moves it.
        PressDragArea {
            id: titleArea
            anchors.fill: parent
            draggable: panel.editing
            cursorShape: !panel.editing ? Qt.PointingHandCursor
                       : (titleArea.pressed && titleArea.dragged ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
            onClicked: {
                if (!titleArea.dragged)
                    panel.area.layout.setCollapsed(panel.dockId, !panel.collapsed)
            }
            onDragStarted: panel.area.beginPanelDrag(panel.dockId, panel.title)
            onDragMoved: function (x, y) {
                panel.area.updatePanelDrag(titleArea.mapToItem(panel.area, x, y))
            }
            onDropped: panel.area.finishPanelDrag()
            onDragCanceled: panel.area.cancelPanelDrag()
        }
    }

    Item {
        id: body
        visible: !panel.collapsed
        anchors.top: parent.top
        anchors.topMargin: header.height
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }

    // Edit Mode's outline, over the panel.
    Rectangle {
        anchors.fill: parent
        visible: panel.editing
        color: "transparent"
        border.color: Style.dockEditEdge
        z: 10
    }
}
