import QtQuick
import SeventhSlide

// A shape's line, or the edge of the frame behind a box's words: its colour,
// width and dash, and an open line's ends
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    objectName: "sideLineSection"
    visible: sec.side.fillable
    dialog: sec.side.dialog
    sectionId: "line"
    title: qsTr("Line")
    SidebarRow {
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideStroke"
            dialog: sec.dialog
            prop: "stroke"
            icon: "lineColor"
            alpha: true
            dialogTitle: qsTr("Line color")
        }
    }
    SidebarRow {
        label: qsTr("Width")
        SidebarNumber {
            objectName: "sideStrokeWidth"
            dialog: sec.dialog
            prop: "stroke_width"
            unit: "px"
        }
    }
    SidebarRow {
        label: qsTr("Dash")
        SidebarChoice {
            objectName: "sideLineDash"
            dialog: sec.dialog
            prop: "line_dash"
            options: [
                { value: "solid", label: qsTr("Solid") },
                { value: "dash", label: qsTr("Dashed") },
                { value: "dot", label: qsTr("Dotted") },
                { value: "dash_dot", label: qsTr("Dash-dot") }
            ]
        }
    }
    // An open outline's ends.
    SidebarRow {
        visible: sec.side.shapeOpen
        label: qsTr("Start")
        SidebarChoice {
            objectName: "sideLineStart"
            dialog: sec.dialog
            prop: "line_start"
            options: sec.side.lineEnds
        }
    }
    SidebarRow {
        visible: sec.side.shapeOpen
        label: qsTr("End")
        SidebarChoice {
            objectName: "sideLineEnd"
            dialog: sec.dialog
            prop: "line_end"
            options: sec.side.lineEnds
        }
    }
}
