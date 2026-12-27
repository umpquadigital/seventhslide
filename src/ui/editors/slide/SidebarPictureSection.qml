import QtQuick
import SeventhSlide

// A picture
SidebarSection {
    id: sec
    visible: sec.side.has && sec.side.type === "image" && sec.dialog.selSupports("fit")
    sectionId: "picture"
    title: qsTr("Picture")
    SidebarRow {
        label: qsTr("Fit")
        SidebarChoice {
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
    SidebarPairRow {
        visible: sec.side.binding === "static"
        label: qsTr("Crop")
        dialog: sec.dialog
        props: ["crop_left", "crop_right"]
        labels: ["L", "R"]
        percent: true
    }
    SidebarPairRow {
        visible: sec.side.binding === "static"
        label: ""
        dialog: sec.dialog
        props: ["crop_top", "crop_bottom"]
        labels: ["T", "B"]
        percent: true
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
        }
    }
}
