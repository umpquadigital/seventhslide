import QtQuick
import SeventhSlide

// Size and position
SidebarSection {
    id: sec
    visible: sec.side.has
    sectionId: "geometry"
    title: qsTr("Size and position")
    SidebarPairRow {
        label: qsTr("Position")
        dialog: sec.dialog
        props: ["x", "y"]
        labels: ["X", "Y"]
        fieldWidth: 64
    }
    SidebarPairRow {
        label: qsTr("Size")
        dialog: sec.dialog
        props: ["width", "height"]
        labels: ["W", "H"]
        fieldWidth: 64
    }
    SidebarRow {
        label: qsTr("Rotation")
        SidebarNumber {
            dialog: sec.dialog
            prop: "rotation"
            unit: "°"
        }
    }
    SidebarRow {
        label: qsTr("Opacity")
        SidebarNumber {
            objectName: "sideOpacity"
            dialog: sec.dialog
            prop: "opacity"
            percent: true
        }
    }
}
