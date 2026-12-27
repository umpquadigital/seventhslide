pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The Insert tab: a new object of each kind the document takes, and the
// Fields window.
Row {
    id: tab
    required property SlideEditState dialog
    /// The ids of the kinds offered; the theme's list leaves Message out.
    readonly property var kinds: tab.dialog.isTextTheme
        ? tab.dialog.edit.theme.insertKinds.map(k => k.id).concat("message")
        : ["text", "image", "video", "table", "indicator", "clock", "message"]
    /// The palette's cells, in order. A theme has no drawing.
    readonly property var shapeCells: {
        const drawing = tab.dialog.isFreeform
        const shape = (id, icon, hint) => ({ id: "shape:" + id, icon: icon, hint: hint })
        const draw = (id, icon, hint) => ({ id: "draw:" + id, icon: icon, hint: hint,
                                            on: tab.dialog.drawTool === id })
        const cells = [
            shape("rectangle", "shapeRect", qsTr("Rectangle")),
            shape("rounded_rect", "shapeRound", qsTr("Rounded rectangle")),
            shape("ellipse", "shapeEllipse", qsTr("Ellipse")),
            shape("triangle", "shapeTriangle", qsTr("Triangle")),
            shape("right_triangle", "shapeRightTriangle", qsTr("Right triangle"))
        ]
        if (drawing)
            cells.push(draw("line", "shapeLine", qsTr("Line")))
        cells.push(shape("arrow", "shapeArrow", qsTr("Arrow")),
                   shape("star", "shapeStar", qsTr("Star")),
                   shape("rhombus", "shapeRhombus", qsTr("Rhombus")),
                   shape("polygon", "shapePolygon", qsTr("Polygon")),
                   shape("double_arrow", "shapeDoubleArrow", qsTr("Double arrow")),
                   shape("cloud", "shapeCallout", qsTr("Cloud callout")))
        if (drawing)
            cells.push(draw("curve", "shapeCurve", qsTr("Curve")),
                       draw("polyline", "pen", qsTr("Freeform")))
        return cells
    }

    component InsertButton: RibbonButton {
        id: button
        required property string kind
        visible: tab.kinds.includes(button.kind)
        onClicked: tab.dialog.insert(button.kind)
    }

    RibbonGroup {
        row1: [
            InsertButton { kind: "text"; icon: "textBox"; label: qsTr("Text box") },
            InsertButton { kind: "lyrics"; icon: "song"; label: qsTr("Lyrics box") },
            InsertButton { objectName: "ribbonInsertUpcoming"; kind: "upcoming"; icon: "advance"; label: qsTr("Upcoming lines") },
            InsertButton { kind: "bible_text"; icon: "bible"; label: qsTr("Bible box") },
            InsertButton { kind: "image"; icon: "image"; label: qsTr("Picture") },
            InsertButton { objectName: "ribbonInsertVideo"; kind: "video"; icon: "video"; label: qsTr("Video") }
        ]
        row2: [
            InsertButton { objectName: "ribbonInsertTable"; kind: "table"; icon: "table"; label: qsTr("Table") },
            InsertButton { kind: "indicator"; icon: "indicator"; label: qsTr("Indicator") },
            InsertButton { kind: "clock"; icon: "clock"; label: qsTr("Clock") },
            InsertButton { objectName: "ribbonInsertMessage"; kind: "message"; icon: "message"; label: qsTr("Message") },
            InsertButton { kind: "countdown"; icon: "timer"; label: qsTr("Video countdown") }
        ]
    }
    RibbonGroup {
        tall: [
            RibbonShapes {
                objectName: "ribbonInsertShape"
                cells: tab.shapeCells
                onClicked: function (id) {
                    const kind = id.slice(id.indexOf(":") + 1)
                    if (id.startsWith("shape:"))
                        tab.dialog.insert("shape", kind)
                    else
                        tab.dialog.startDrawing(tab.dialog.drawTool === kind ? "" : kind)
                }
            }
        ]
    }
    RibbonGroup {
        visible: ["video_area", "image_area", "web_area"].some(kind => tab.kinds.includes(kind))
        row1: [
            InsertButton { kind: "video_area"; icon: "video"; label: qsTr("Video area") },
            InsertButton { kind: "image_area"; icon: "image"; label: qsTr("Image area") }
        ]
        row2: [
            InsertButton { kind: "web_area"; icon: "globe"; label: qsTr("Web area") }
        ]
    }
    RibbonGroup {
        row1: [
            RibbonButton {
                icon: "braces"
                label: qsTr("Field")
                onClicked: tab.dialog.fieldsAsked()
            }
        ]
    }
}
