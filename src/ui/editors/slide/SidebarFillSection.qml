import QtQuick
import SeventhSlide

// A shape's fill, or the frame behind a box's words
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    objectName: "sideFillSection"
    visible: sec.side.fillable && !sec.side.shapeOpen
    dialog: sec.side.dialog
    sectionId: "fill"
    title: qsTr("Fill")
    SidebarRow {
        id: fillKindRow
        wide: true
        label: ""
        // None / Solid / Gradient / Picture: one strip, the row,
        // its four parts even (a part sized to its label shifts
        // when the chosen one's goes bold).
        Item {
            id: fillPick
            objectName: "sideFillKind"
            readonly property var kinds: ["none", "solid", "gradient", "picture"]
            readonly property string value: String(sec.side.sel.fill_kind)
            signal picked(var value)
            width: fillKindRow.width - 20
            height: fillKindStrip.implicitHeight
            SegmentedControl {
                id: fillKindStrip
                width: parent.width
                stretch: true
                options: [qsTr("None"), qsTr("Solid"), qsTr("Gradient"), qsTr("Picture")]
                current: Math.max(0, fillPick.kinds.indexOf(fillPick.value))
                onChosen: function (index) { fillPick.picked(fillPick.kinds[index]) }
            }
            onPicked: function (v) {
                // A picture fill without a picture yet asks for one.
                if (v === "picture" && !String(sec.side.sel.fill_picture_file || "").length)
                    sec.dialog.mediaFileAsked("fill")
                else
                    sec.side.setProp("fill_kind", v)
            }
        }
    }
    // A gradient: its kind, its angle, the colours at its ends.
    SidebarRow {
        visible: sec.side.fillKind === "gradient"
        label: qsTr("Gradient")
        SidebarChoice {
            objectName: "sideGradientKind"
            dialog: sec.dialog
            prop: "gradient_kind"
            options: [
                { value: "linear", label: qsTr("Linear") },
                { value: "radial", label: qsTr("Radial") }
            ]
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "gradient" && String(sec.side.sel.gradient_kind) !== "radial"
        label: qsTr("Angle")
        SidebarNumber {
            objectName: "sideGradientAngle"
            dialog: sec.dialog
            prop: "gradient_angle"
            unit: "°"
            step: 15
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "gradient" && String(sec.side.sel.gradient_kind) === "radial"
        label: qsTr("Center")
        SidebarNumber {
            objectName: "sideGradientCenterX"
            dialog: sec.dialog
            prop: "gradient_center_x"
            percent: true
            label: "X"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
        SidebarNumber {
            objectName: "sideGradientCenterY"
            dialog: sec.dialog
            prop: "gradient_center_y"
            percent: true
            label: "Y"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "gradient"
        label: qsTr("From")
        SidebarColor {
            objectName: "sideGradientFrom"
            dialog: sec.dialog
            prop: "gradient_from"
            alpha: true
            dialogTitle: qsTr("Gradient start")
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "gradient"
        label: qsTr("To")
        SidebarColor {
            objectName: "sideGradientTo"
            dialog: sec.dialog
            prop: "gradient_to"
            alpha: true
            dialogTitle: qsTr("Gradient end")
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "solid"
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideFill"
            dialog: sec.dialog
            prop: "fill"
            alpha: true
            dialogTitle: qsTr("Fill color")
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "picture"
        // The file's title: files are stored under names of their own.
        label: sec.side.sel.fill_picture_file
               ? sec.dialog.mediaName(false, sec.side.sel.fill_picture_file) : qsTr("No picture")
        AppButton {
            objectName: "sideFillPictureChange"
            size: "compact"
            label: qsTr("Change…")
            onClicked: sec.dialog.mediaFileAsked("fill")
        }
    }
    SidebarRow {
        visible: sec.side.fillKind === "picture"
        label: qsTr("Fit")
        SidebarChoice {
            objectName: "sideFillPictureFit"
            dialog: sec.dialog
            prop: "fill_picture_fit"
            options: sec.side.fits
        }
    }
}
