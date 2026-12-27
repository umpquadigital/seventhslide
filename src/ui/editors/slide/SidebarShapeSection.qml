import QtQuick
import SeventhSlide

// A shape
SidebarSection {
    id: sec
    visible: sec.side.has && sec.side.type === "shape"
    sectionId: "shape"
    title: qsTr("Shape")
    SidebarChoiceRow {
        visible: sec.side.sel.shape_kind !== "drawn"
        label: qsTr("Kind")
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
    // A drawn shape is its points; it may join up and fill.
    SidebarToggleRow {
        visible: sec.side.sel.shape_kind === "drawn"
        label: qsTr("Closed")
        controlName: "sideShapeClosed"
        dialog: sec.dialog
        prop: "shape_closed"
        controlEnabled: (sec.side.sel.shape_path || []).length >= 3
    }
    SidebarNumberRow {
        visible: sec.side.sel.shape_kind === "rounded_rect"
        label: qsTr("Corner")
        controlName: "sideShapeCorner"
        dialog: sec.dialog
        prop: "shape_corner"
        isFloat: true
        step: 0.02
    }
    SidebarNumberRow {
        visible: sec.side.sel.shape_kind === "polygon" || sec.side.sel.shape_kind === "star"
        label: sec.side.sel.shape_kind === "star" ? qsTr("Points") : qsTr("Sides")
        dialog: sec.dialog
        prop: "shape_points"
    }
    SidebarNumberRow {
        visible: sec.side.sel.shape_kind === "star"
        label: qsTr("Inner radius")
        dialog: sec.dialog
        prop: "shape_inner"
        isFloat: true
        step: 0.02
    }
    SidebarNumberRow {
        visible: sec.side.arrow
        label: qsTr("Head")
        dialog: sec.dialog
        prop: "shape_head"
        isFloat: true
        step: 0.02
    }
    SidebarNumberRow {
        visible: sec.side.arrow
        label: qsTr("Shaft")
        dialog: sec.dialog
        prop: "shape_thickness"
        isFloat: true
        step: 0.02
    }
}
