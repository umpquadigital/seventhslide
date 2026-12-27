pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The shape palette on the Insert tab: one outlined grid of glyph cells, two
// rows high. ``cells`` are [{id, icon, hint, on}]; ``clicked(id)``
// says which was pressed. A drawing tool that is running is ``on``.
Rectangle {
    id: palette
    property var cells: []
    signal clicked(string id)

    readonly property int columns: Math.ceil(palette.cells.length / 2)
    readonly property int cellSize: Style.ribbonH + 2
    readonly property int glyph: Style.ribbonIcon + 2

    implicitWidth: palette.columns * palette.cellSize + 2
    implicitHeight: Style.ribbonTallH
    radius: Style.radiusSmall
    color: Style.fieldFace
    border.color: Style.controlEdge
    clip: true

    Grid {
        x: 1
        y: 1
        columns: palette.columns
        Repeater {
            model: palette.cells
            delegate: Rectangle {
                id: cell
                required property var modelData
                readonly property bool on: !!cell.modelData.on
                readonly property string hint: cell.modelData.hint ? String(cell.modelData.hint) : ""
                Accessible.role: Accessible.Button
                Accessible.name: cell.hint
                width: palette.cellSize
                height: (palette.height - 2) / 2
                color: cell.on ? Style.accent : (hover.containsMouse ? Style.btnGhostHover : "transparent")
                Glyph {
                    anchors.centerIn: parent
                    side: palette.glyph
                    source: Icons.url(String(cell.modelData.icon), cell.on ? Style.textOnAccent : Style.text, 2)
                }
                HintTip {
                    text: cell.hint
                    shown: hover.containsMouse
                    down: hover.pressed
                }
                ClickArea {
                    id: hover
                    onClicked: palette.clicked(String(cell.modelData.id))
                }
            }
        }
    }
}
