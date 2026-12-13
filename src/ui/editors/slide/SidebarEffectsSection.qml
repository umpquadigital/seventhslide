import QtQuick
import SeventhSlide

// Effects: round the shape, frame or picture; on the words
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    objectName: "sideEffectsSection"
    visible: sec.side.effectable
    dialog: sec.side.dialog
    sectionId: "effects"
    title: qsTr("Effects")
    SidebarRow {
        label: qsTr("Shadow")
        SidebarToggle {
            objectName: "sideShadowOn"
            dialog: sec.dialog
            prop: "shadow_on"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideShadowColor"
            dialog: sec.dialog
            prop: "shadow_color"
            alpha: true
            dialogTitle: qsTr("Shadow color")
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Blur")
        SidebarNumber {
            objectName: "sideShadowBlur"
            dialog: sec.dialog
            prop: "shadow_blur"
            unit: "px"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Distance")
        SidebarNumber {
            objectName: "sideShadowDistance"
            dialog: sec.dialog
            prop: "shadow_distance"
            unit: "px"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Angle")
        SidebarNumber {
            objectName: "sideShadowAngle"
            dialog: sec.dialog
            prop: "shadow_angle"
            unit: "°"
            step: 15
        }
    }
    SidebarRow {
        label: qsTr("Glow")
        SidebarToggle {
            objectName: "sideGlowOn"
            dialog: sec.dialog
            prop: "glow_on"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.glow_on
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideGlowColor"
            dialog: sec.dialog
            prop: "glow_color"
            alpha: true
            dialogTitle: qsTr("Glow color")
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.glow_on
        label: qsTr("Size")
        SidebarNumber {
            objectName: "sideGlowSize"
            dialog: sec.dialog
            prop: "glow_size"
            unit: "px"
        }
    }
    SidebarRow {
        label: qsTr("Soft edge")
        SidebarNumber {
            objectName: "sideSoftEdge"
            dialog: sec.dialog
            prop: "soft_edge"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.textLike
        label: qsTr("Text outline")
        SidebarNumber {
            objectName: "sideTextOutlineWidth"
            dialog: sec.dialog
            prop: "text_outline_width"
            unit: "px"
            isFloat: true
            step: 0.5
        }
    }
    SidebarRow {
        visible: sec.side.textLike && Number(sec.side.sel.text_outline_width) > 0
        label: qsTr("Outline color")
        SidebarColor {
            objectName: "sideTextOutlineColor"
            dialog: sec.dialog
            prop: "text_outline_color"
            letter: "A"
            dialogTitle: qsTr("Text outline color")
        }
    }
    SidebarRow {
        visible: sec.side.textLike
        label: qsTr("Text shadow")
        SidebarToggle {
            objectName: "sideTextShadowOn"
            dialog: sec.dialog
            prop: "text_shadow_on"
        }
    }
    SidebarRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideTextShadowColor"
            dialog: sec.dialog
            prop: "text_shadow_color"
            letter: "A"
            alpha: true
            dialogTitle: qsTr("Text shadow color")
        }
    }
    SidebarRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Blur")
        SidebarNumber {
            objectName: "sideTextShadowBlur"
            dialog: sec.dialog
            prop: "text_shadow_blur"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Distance")
        SidebarNumber {
            objectName: "sideTextShadowDistance"
            dialog: sec.dialog
            prop: "text_shadow_distance"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Angle")
        SidebarNumber {
            objectName: "sideTextShadowAngle"
            dialog: sec.dialog
            prop: "text_shadow_angle"
            unit: "°"
            step: 15
        }
    }
}
