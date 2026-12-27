import QtQuick
import SeventhSlide

// Effects: round the shape, frame or picture; on the words
SidebarSection {
    id: sec
    objectName: "sideEffectsSection"
    visible: sec.dialog.selSupports("effects")
    sectionId: "effects"
    title: qsTr("Effects")
    SidebarToggleRow {
        label: qsTr("Shadow")
        controlName: "sideShadowOn"
        dialog: sec.dialog
        prop: "shadow_on"
    }
    SidebarRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Color")
        SidebarColor {
            dialog: sec.dialog
            prop: "shadow_color"
            alpha: true
            dialogTitle: qsTr("Shadow color")
        }
    }
    SidebarNumberRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Blur")
        controlName: "sideShadowBlur"
        dialog: sec.dialog
        prop: "shadow_blur"
        unit: "px"
    }
    SidebarNumberRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Distance")
        dialog: sec.dialog
        prop: "shadow_distance"
        unit: "px"
    }
    SidebarNumberRow {
        visible: !!sec.side.sel.shadow_on
        label: qsTr("Angle")
        controlName: "sideShadowAngle"
        dialog: sec.dialog
        prop: "shadow_angle"
        unit: "°"
        step: 15
    }
    SidebarToggleRow {
        label: qsTr("Glow")
        controlName: "sideGlowOn"
        dialog: sec.dialog
        prop: "glow_on"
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
    SidebarNumberRow {
        visible: !!sec.side.sel.glow_on
        label: qsTr("Size")
        dialog: sec.dialog
        prop: "glow_size"
        unit: "px"
    }
    SidebarNumberRow {
        label: qsTr("Soft edge")
        controlName: "sideSoftEdge"
        dialog: sec.dialog
        prop: "soft_edge"
        unit: "px"
    }
    SidebarNumberRow {
        visible: sec.side.textLike
        label: qsTr("Text outline")
        controlName: "sideTextOutlineWidth"
        dialog: sec.dialog
        prop: "text_outline_width"
        unit: "px"
        isFloat: true
        step: 0.5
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
    SidebarToggleRow {
        visible: sec.side.textLike
        label: qsTr("Text shadow")
        controlName: "sideTextShadowOn"
        dialog: sec.dialog
        prop: "text_shadow_on"
    }
    SidebarRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Color")
        SidebarColor {
            dialog: sec.dialog
            prop: "text_shadow_color"
            letter: "A"
            alpha: true
            dialogTitle: qsTr("Text shadow color")
        }
    }
    SidebarNumberRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Blur")
        dialog: sec.dialog
        prop: "text_shadow_blur"
        unit: "px"
    }
    SidebarNumberRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Distance")
        controlName: "sideTextShadowDistance"
        dialog: sec.dialog
        prop: "text_shadow_distance"
        unit: "px"
    }
    SidebarNumberRow {
        visible: sec.side.textLike && !!sec.side.sel.text_shadow_on
        label: qsTr("Angle")
        dialog: sec.dialog
        prop: "text_shadow_angle"
        unit: "°"
        step: 15
    }
}
