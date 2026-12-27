import QtQuick
import SeventhSlide

// A theme's lyrics box: the lines
SidebarSection {
    id: sec
    visible: sec.side.lyrics
    sectionId: "lines"
    title: qsTr("Lines")
    SidebarRow {
        label: qsTr("Slide breaks")
        SidebarSlideBreaks {
            id: breaks
            objectName: "sideSongBreaks"
            dialog: sec.dialog
            countable: true
        }
    }
    SidebarChoiceRow {
        visible: breaks.mode === "output"
        label: qsTr("Output")
        controlName: "sideSongBreaksOutput"
        dialog: sec.dialog
        from: "setting"
        prop: "slide_breaks_from"
        fieldWidth: 130
        options: breaks.outputs
    }
    SidebarNumberRow {
        visible: breaks.mode === "fixed"
        label: qsTr("Lines per slide")
        controlName: "sideFollowLines"
        dialog: sec.dialog
        from: "setting"
        prop: "follow_lines"
        minValue: 1
    }
    SidebarToggleRow {
        visible: breaks.mode === "fixed"
        label: qsTr("Only show these lines")
        controlName: "sideActiveLinesOnly"
        dialog: sec.dialog
        from: "setting"
        prop: "active_lines_only"
    }
    SidebarToggleRow {
        label: qsTr("Fluid slides")
        controlName: "sideFluid"
        dialog: sec.dialog
        from: "setting"
        prop: "fluid_slides"
    }
    SidebarNumberRow {
        visible: !!sec.dialog.setting("fluid_slides")
        label: qsTr("Verse gap")
        dialog: sec.dialog
        from: "setting"
        prop: "verse_gap"
        unit: "px"
    }
    SidebarToggleRow {
        visible: breaks.mode === "fixed"
        label: qsTr("No mixed tops")
        controlName: "sideNoMixedTops"
        dialog: sec.dialog
        from: "setting"
        prop: "prevent_mixed_active"
    }
    SidebarToggleRow {
        visible: !sec.side.following
        label: qsTr("Balance wrapped lines")
        dialog: sec.dialog
        from: "setting"
        prop: "balance_wrapped_lines"
    }
    SidebarNumberRow {
        visible: !sec.side.following && !!sec.dialog.setting("balance_wrapped_lines")
        label: qsTr("Balance")
        dialog: sec.dialog
        from: "setting"
        prop: "balance_wrapped_strength"
        unit: "%"
        step: 5
    }
}
