pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// A table: its size, its look, and its cells' words
SidebarSection {
    id: sec
    visible: sec.side.has && sec.side.type === "table"
    sectionId: "table"
    title: qsTr("Table")
    SidebarRow {
        label: qsTr("Size")
        SidebarNumber {
            objectName: "sideTableRows"
            dialog: sec.dialog
            prop: "table_rows"
            label: qsTr("Rows")
            fieldWidth: 56
        }
        SidebarNumber {
            objectName: "sideTableColumns"
            dialog: sec.dialog
            prop: "table_columns"
            label: qsTr("Cols")
            fieldWidth: 56
        }
    }
    SidebarRow {
        label: qsTr("Header row")
        SidebarToggle {
            objectName: "sideTableHeader"
            dialog: sec.dialog
            prop: "table_header"
        }
    }
    SidebarRow {
        label: qsTr("Banded rows")
        SidebarToggle {
            objectName: "sideTableBanding"
            dialog: sec.dialog
            prop: "table_banding"
        }
    }
    SidebarRow {
        label: qsTr("Borders")
        SidebarColor {
            objectName: "sideTableBorderColor"
            dialog: sec.dialog
            prop: "table_border_color"
            icon: "lineColor"
            alpha: true
            dialogTitle: qsTr("Border color")
        }
        SidebarNumber {
            objectName: "sideTableBorderWidth"
            dialog: sec.dialog
            prop: "table_border_width"
            fieldWidth: 64
            unit: "px"
        }
    }
    // The cells, row by row, each written when it is left. The
    // model is a count, so a commit keeps every field (and where
    // the operator clicked next); wide tables scroll sideways.
    Flickable {
        id: cellScroll
        width: parent.width
        implicitHeight: cellGrid.height + 10
        contentWidth: cellGrid.width + 20
        contentHeight: cellGrid.height
        flickableDirection: Flickable.HorizontalFlick
        interactive: contentWidth > width
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        Grid {
            id: cellGrid
            objectName: "sideTableCells"
            readonly property int cols: Math.max(1, Number(sec.side.sel.table_columns))
            readonly property real cellW: Math.max(64, (cellScroll.width - 20 - (cellGrid.cols - 1) * cellGrid.spacing)
                                                       / cellGrid.cols)
            x: 10
            columns: cellGrid.cols
            spacing: 4
            Repeater {
                model: sec.side.has && sec.side.type === "table"
                       ? Number(sec.side.sel.table_rows) * Number(sec.side.sel.table_columns) : 0
                delegate: DialogField {
                    id: cellField
                    required property int index
                    accessibleName: qsTr("Row %1, column %2").arg(Math.floor(cellField.index / cellGrid.cols) + 1)
                                                             .arg(cellField.index % cellGrid.cols + 1)
                    width: cellGrid.cellW
                    text: String((sec.side.sel.table_cells || [])[cellField.index] || "")
                    onCommitted: function (value) {
                        const cells = (sec.side.sel.table_cells || []).slice()
                        if (cells[cellField.index] === value)
                            return
                        cells[cellField.index] = value
                        sec.side.setProp("table_cells", cells)
                    }
                }
            }
        }
    }
}
