import QtQuick
import SeventhSlide

// A shape
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has && sec.side.type === "shape"
    dialog: sec.side.dialog
    sectionId: "shape"
    title: qsTr("Shape")
    SidebarRow {
        visible: sec.side.sel.shape_kind !== "drawn"
        label: qsTr("Kind")
        SidebarChoice {
            objectName: "sideShapeKind"
            dialog: sec.dialog
            prop: "shape_kind"
            options: [
                { value: "rectangle", label: qsTr("Rectangle") },
                { value: "rounded_rect", label: qsTr("Rounded rectangle") },
                { value: "ellipse", label: qsTr("Ellipse") },
                { value: "triangle", label: qsTr("Triangle") },
                { value: "right_triangle", label: qsTr("Right triangle") },
                { value: "rhombus", label: qsTr("Rhombus") },
                { value: "polygon", label: qsTr("Polygon") },
                { value: "star", label: qsTr("Star") },
                { value: "arrow", label: qsTr("Arrow") },
                { value: "double_arrow", label: qsTr("Double arrow") },
                { value: "cloud", label: qsTr("Cloud callout") }
            ]
        }
    }
    // A drawn shape is its points; it may join up and fill.
    SidebarRow {
        visible: sec.side.sel.shape_kind === "drawn"
        label: qsTr("Closed")
        SidebarToggle {
            objectName: "sideShapeClosed"
            dialog: sec.dialog
            prop: "shape_closed"
            enabled: (sec.side.sel.shape_path || []).length >= 3
        }
    }
    SidebarRow {
        visible: sec.side.sel.shape_kind === "rounded_rect"
        label: qsTr("Corner")
        SidebarNumber {
            objectName: "sideShapeCorner"
            dialog: sec.dialog
            prop: "shape_corner"
            isFloat: true
            step: 0.02
        }
    }
    SidebarRow {
        visible: sec.side.sel.shape_kind === "polygon" || sec.side.sel.shape_kind === "star"
        label: sec.side.sel.shape_kind === "star" ? qsTr("Points") : qsTr("Sides")
        SidebarNumber {
            objectName: "sideShapePoints"
            dialog: sec.dialog
            prop: "shape_points"
        }
    }
    SidebarRow {
        visible: sec.side.sel.shape_kind === "star"
        label: qsTr("Inner radius")
        SidebarNumber {
            objectName: "sideShapeInner"
            dialog: sec.dialog
            prop: "shape_inner"
            isFloat: true
            step: 0.02
        }
    }
    SidebarRow {
        visible: sec.side.arrow
        label: qsTr("Head")
        SidebarNumber {
            objectName: "sideShapeHead"
            dialog: sec.dialog
            prop: "shape_head"
            isFloat: true
            step: 0.02
        }
    }
    SidebarRow {
        visible: sec.side.arrow
        label: qsTr("Shaft")
        SidebarNumber {
            objectName: "sideShapeThickness"
            dialog: sec.dialog
            prop: "shape_thickness"
            isFloat: true
            step: 0.02
        }
    }
}
