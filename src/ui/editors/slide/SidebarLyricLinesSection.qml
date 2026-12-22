import QtQuick
import SeventhSlide

// A theme's lyrics box: the lines
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.lyrics
    dialog: sec.side.dialog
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
    SidebarRow {
        visible: breaks.mode === "output"
        label: qsTr("Output")
        SidebarChoice {
            objectName: "sideSongBreaksOutput"
            dialog: sec.dialog
            from: "setting"
            prop: "slide_breaks_from"
            fieldWidth: 130
            options: breaks.outputs
        }
    }
    SidebarRow {
        visible: breaks.mode === "fixed"
        label: qsTr("Lines per slide")
        SidebarNumber {
            objectName: "sideFollowLines"
            dialog: sec.dialog
            from: "setting"
            prop: "follow_lines"
            minValue: 1
        }
    }
    SidebarRow {
        visible: breaks.mode === "fixed"
        label: qsTr("Only show these lines")
        SidebarToggle {
            objectName: "sideActiveLinesOnly"
            dialog: sec.dialog
            from: "setting"
            prop: "active_lines_only"
        }
    }
    SidebarRow {
        label: qsTr("Fluid slides")
        SidebarToggle {
            objectName: "sideFluid"
            dialog: sec.dialog
            from: "setting"
            prop: "fluid_slides"
        }
    }
    SidebarRow {
        visible: !!sec.dialog.setting("fluid_slides")
        label: qsTr("Verse gap")
        SidebarNumber {
            objectName: "sideVerseGap"
            dialog: sec.dialog
            from: "setting"
            prop: "verse_gap"
            unit: "px"
        }
    }
    SidebarRow {
        visible: breaks.mode === "fixed"
        label: qsTr("No mixed tops")
        SidebarToggle {
            objectName: "sideNoMixedTops"
            dialog: sec.dialog
            from: "setting"
            prop: "prevent_mixed_active"
        }
    }
    SidebarRow {
        visible: !sec.side.following
        label: qsTr("Balance wrapped lines")
        SidebarToggle {
            objectName: "sideBalance"
            dialog: sec.dialog
            from: "setting"
            prop: "balance_wrapped_lines"
        }
    }
    SidebarRow {
        visible: !sec.side.following && !!sec.dialog.setting("balance_wrapped_lines")
        label: qsTr("Balance")
        SidebarNumber {
            objectName: "sideBalanceStrength"
            dialog: sec.dialog
            from: "setting"
            prop: "balance_wrapped_strength"
            unit: "%"
            step: 5
        }
    }
}
