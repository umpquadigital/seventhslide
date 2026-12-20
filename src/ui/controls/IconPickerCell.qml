import QtQuick
import SeventhSlide

// A table row's icon choice (a stack's): the glyph alone, as the row's other
// cells draw their content, with no button's face. The caller sizes it to the
// cell, and the whole cell is the target: under the pointer it takes a faint
// fill and its glyph brightens; while its grid is open it keeps the fill and
// is ringed as an open dropdown is. The grid (IconPickerButton's)
// drops from its left edge, over the row rather than off the table.
Item {
    id: cell
    property var icons: []
    property string current: ""
    readonly property bool menuOpen: grid.visible
    readonly property bool hovered: area.containsMouse && cell.enabled
    /// Its tip under the pointer.
    property string hint: qsTr("Icon")
    property string accessibleName: cell.hint
    signal picked(string id)

    function clicked() {
        grid.visible ? grid.close() : grid.openAt()
    }

    implicitWidth: 40
    implicitHeight: Style.controlH
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.Button
    Accessible.name: cell.accessibleName
    Accessible.onPressAction: {
        if (cell.enabled)
            cell.clicked()
    }
    Accessible.focusable: cell.activeFocusOnTab

    activeFocusOnTab: Modals.tabReaches(cell)
    Keys.forwardTo: [ring]

    FocusRing {
        id: ring
        onPressed: cell.clicked()
    }

    Rectangle {
        anchors.fill: parent
        radius: Style.radiusSmall
        color: area.containsPress ? Qt.rgba(1, 1, 1, 0.04)
             : cell.menuOpen ? Qt.rgba(1, 1, 1, 0.08)
             : cell.hovered ? Qt.rgba(1, 1, 1, 0.06)
             : "transparent"
        border.width: cell.menuOpen ? 1 : 0
        border.color: Style.focusEdge
    }
    Image {
        anchors.centerIn: parent
        width: 16
        height: 16
        source: Icons.url(cell.current,
                          cell.hovered || cell.menuOpen ? Style.textBright : Style.textSoft, 2)
        sourceSize: Qt.size(16, 16)
    }
    HintTip {
        text: cell.hint
        shown: area.containsMouse
        down: area.pressed || cell.menuOpen
    }
    MouseArea {
        id: area
        anchors.fill: parent
        enabled: cell.enabled
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: cell.clicked()
    }

    IconGridMenu {
        id: grid
        anchorItem: cell
        alignRight: false
        icons: cell.icons
        current: cell.current
        onPicked: function (id) { cell.picked(id) }
    }
}
