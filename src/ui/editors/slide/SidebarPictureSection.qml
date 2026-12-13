import QtQuick
import SeventhSlide

// A picture
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has && sec.side.type === "image" && sec.dialog.selSupports("fit")
    dialog: sec.side.dialog
    sectionId: "picture"
    title: qsTr("Picture")
    SidebarRow {
        label: qsTr("Fit")
        SidebarChoice {
            objectName: "sideObjectFit"
            dialog: sec.dialog
            prop: "object_fit"
            options: sec.side.fits
        }
    }
    SidebarRow {
        visible: sec.side.binding === "static"
        label: sec.side.sel.filename ? sec.dialog.mediaName(false, sec.side.sel.filename) : qsTr("No picture")
        AppButton {
            objectName: "sidePictureChange"
            size: "compact"
            label: qsTr("Change…")
            onClicked: sec.dialog.mediaFileAsked("element")
        }
    }
    // The crop: what is cut off each edge, as a share of the picture.
    SidebarRow {
        visible: sec.side.binding === "static"
        label: qsTr("Crop")
        SidebarNumber {
            objectName: "sideCropLeft"
            dialog: sec.dialog
            prop: "crop_left"
            percent: true
            label: "L"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
        SidebarNumber {
            objectName: "sideCropRight"
            dialog: sec.dialog
            prop: "crop_right"
            percent: true
            label: "R"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        visible: sec.side.binding === "static"
        label: ""
        SidebarNumber {
            objectName: "sideCropTop"
            dialog: sec.dialog
            prop: "crop_top"
            percent: true
            label: "T"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
        SidebarNumber {
            objectName: "sideCropBottom"
            dialog: sec.dialog
            prop: "crop_bottom"
            percent: true
            label: "B"
            fieldWidth: 56
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        visible: sec.side.binding === "static"
        label: qsTr("Recolor")
        SidebarChoice {
            objectName: "sideRecolor"
            dialog: sec.dialog
            prop: "recolor"
            options: [
                { value: "none", label: qsTr("None") },
                { value: "grayscale", label: qsTr("Grayscale") },
                { value: "tint", label: qsTr("Tint") }
            ]
        }
    }
    SidebarRow {
        visible: sec.side.binding === "static" && String(sec.side.sel.recolor) === "tint"
        label: qsTr("Tint color")
        SidebarColor {
            objectName: "sideTint"
            dialog: sec.dialog
            prop: "tint"
            dialogTitle: qsTr("Tint color")
        }
    }
    SidebarRow {
        visible: sec.side.binding === "static"
        label: qsTr("Transparency")
        SidebarNumber {
            objectName: "sidePictureTransparency"
            dialog: sec.dialog
            prop: "picture_transparency"
            percent: true
            unit: "%"
            step: 5
        }
    }
}
