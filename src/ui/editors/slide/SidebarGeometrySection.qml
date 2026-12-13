import QtQuick
import SeventhSlide

// Size and position
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has
    dialog: sec.side.dialog
    sectionId: "geometry"
    title: qsTr("Size and position")
    SidebarRow {
        label: qsTr("Position")
        SidebarNumber {
            objectName: "sideX"
            dialog: sec.dialog
            prop: "x"
            label: "X"
            fieldWidth: 64
        }
        SidebarNumber {
            objectName: "sideY"
            dialog: sec.dialog
            prop: "y"
            label: "Y"
            fieldWidth: 64
        }
    }
    SidebarRow {
        label: qsTr("Size")
        SidebarNumber {
            objectName: "sideWidth"
            dialog: sec.dialog
            prop: "width"
            label: "W"
            fieldWidth: 64
        }
        SidebarNumber {
            objectName: "sideHeight"
            dialog: sec.dialog
            prop: "height"
            label: "H"
            fieldWidth: 64
        }
    }
    SidebarRow {
        label: qsTr("Rotation")
        SidebarNumber {
            objectName: "sideRotation"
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
            unit: "%"
            step: 5
        }
    }
}
