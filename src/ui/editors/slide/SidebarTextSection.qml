import QtQuick
import SeventhSlide

// Text options
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    /// An indicator that names verses, not only the slide's number.
    readonly property bool showsVerses: sec.side.type === "indicator"
                                        && sec.side.sel.indicator_shows !== "slide_number"
    visible: sec.side.textLike && sec.side.type !== "table"
    dialog: sec.side.dialog
    sectionId: "text"
    title: qsTr("Text options")
    SidebarRow {
        visible: sec.side.runs
        label: qsTr("Line spacing")
        SidebarNumber {
            objectName: "sideLineHeight"
            dialog: sec.dialog
            from: "paragraph"
            prop: "line_height"
            isFloat: true
            step: 0.05
        }
    }
    SidebarRow {
        visible: sec.side.runs
        label: qsTr("Tracking")
        SidebarNumber {
            objectName: "sideLetterSpacing"
            dialog: sec.dialog
            prop: "letter_spacing"
            isFloat: true
            step: 0.5
        }
    }
    // Shown in capitals or small letters, kept as typed. Chords keep theirs.
    SidebarRow {
        label: qsTr("Case")
        SidebarChoice {
            objectName: "sideTextCase"
            dialog: sec.dialog
            prop: "text_case"
            options: [
                { value: "none", label: qsTr("As typed") },
                { value: "upper", label: qsTr("UPPERCASE") },
                { value: "lower", label: qsTr("lowercase") }
            ]
        }
    }
    SidebarRow {
        visible: sec.side.runs
        label: qsTr("Line gap")
        SidebarNumber {
            objectName: "sideLineGap"
            dialog: sec.dialog
            prop: "line_gap"
            unit: "px"
        }
    }
    // Paragraphs: a text box's own; a theme's body box takes the margins.
    SidebarRow {
        visible: sec.side.staticText
        label: qsTr("Space before")
        SidebarNumber {
            objectName: "sideSpaceBefore"
            dialog: sec.dialog
            from: "paragraph"
            prop: "space_before"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.staticText
        label: qsTr("Space after")
        SidebarNumber {
            objectName: "sideSpaceAfter"
            dialog: sec.dialog
            from: "paragraph"
            prop: "space_after"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.staticText
        label: qsTr("First-line indent")
        SidebarNumber {
            objectName: "sideIndent"
            dialog: sec.dialog
            from: "paragraph"
            prop: "indent"
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.dialog.selSupports("shrink")
        label: qsTr("Shrink text to fit")
        SidebarToggle {
            objectName: "sideShrinkToFit"
            dialog: sec.dialog
            prop: "shrink_to_fit"
        }
    }
    SidebarRow {
        visible: sec.dialog.selSupports("grow")
        label: qsTr("Grow text to fit")
        SidebarToggle {
            objectName: "sideGrowToFit"
            dialog: sec.dialog
            prop: "grow_to_fit"
        }
    }
    // The words set in columns, side by side, each filled in turn.
    SidebarRow {
        visible: sec.side.staticText && !sec.side.sel.cue_linked
        label: qsTr("Columns")
        SidebarNumber {
            objectName: "sideColumns"
            dialog: sec.dialog
            prop: "columns"
            fieldWidth: 56
        }
        SidebarNumber {
            objectName: "sideColumnGap"
            dialog: sec.dialog
            prop: "column_gap"
            visible: Number(sec.side.sel.columns) > 1
            label: qsTr("Gap")
            fieldWidth: 64
            unit: "px"
        }
    }
    SidebarRow {
        visible: sec.side.type === "text"
        label: qsTr("Margins")
        SidebarNumber {
            objectName: "sideMarginLeft"
            dialog: sec.dialog
            prop: "margin_left"
            label: "L"
            fieldWidth: 56
        }
        SidebarNumber {
            objectName: "sideMarginRight"
            dialog: sec.dialog
            prop: "margin_right"
            label: "R"
            fieldWidth: 56
        }
    }
    SidebarRow {
        visible: sec.side.type === "text"
        label: ""
        SidebarNumber {
            objectName: "sideMarginTop"
            dialog: sec.dialog
            prop: "margin_top"
            label: "T"
            fieldWidth: 56
        }
        SidebarNumber {
            objectName: "sideMarginBottom"
            dialog: sec.dialog
            prop: "margin_bottom"
            label: "B"
            fieldWidth: 56
        }
    }
    SidebarRow {
        visible: sec.side.linkedText
        label: qsTr("Upcoming lines color")
        SidebarColor {
            objectName: "sideUpcomingColor"
            dialog: sec.dialog
            prop: "upcoming_color"
            letter: "A"
            dialogTitle: qsTr("Upcoming lines color")
        }
    }
    SidebarRow {
        visible: sec.side.linkedText
        label: qsTr("Upcoming lines size")
        SidebarNumber {
            objectName: "sideUpcomingSize"
            dialog: sec.dialog
            prop: "upcoming_font_size"
        }
    }
    SidebarRow {
        visible: sec.side.linkedText
        label: qsTr("Upcoming lines style")
        SidebarStyle {
            objectName: "sideUpcomingStyle"
            dialog: sec.dialog
            prefix: "upcoming_"
        }
    }
    SidebarRow {
        visible: sec.side.type === "indicator"
        label: qsTr("Shows")
        SidebarChoice {
            objectName: "sideIndicatorShows"
            dialog: sec.dialog
            prop: "indicator_shows"
            fieldWidth: 130
            options: [
                { value: "all", label: qsTr("All verses") },
                { value: "current", label: qsTr("Current verse") },
                { value: "next", label: qsTr("Next verse") },
                { value: "current_next", label: qsTr("Current and next") },
                { value: "remaining", label: qsTr("Current to last") },
                { value: "slide_number", label: qsTr("Slide number") }
            ]
        }
    }
    SidebarRow {
        visible: sec.showsVerses
        label: qsTr("Written as")
        SidebarChoice {
            objectName: "sideIndicatorLabel"
            dialog: sec.dialog
            prop: "indicator_label"
            fieldWidth: 130
            options: [
                { value: "code", label: qsTr("V1") },
                { value: "name", label: qsTr("Verse 1") },
                { value: "type", label: qsTr("Verse") },
                { value: "letter", label: qsTr("V") },
                { value: "number", label: qsTr("1") }
            ]
        }
    }
    SidebarRow {
        // Unused by a theme set to All verses, which shows the whole order on
        // every slide.
        visible: sec.showsVerses
                 && !(sec.dialog.isTheme && sec.side.sel.indicator_shows === "all")
        label: qsTr("With no verse")
        SidebarChoice {
            objectName: "sideIndicatorFallback"
            dialog: sec.dialog
            prop: "indicator_fallback"
            options: [
                { value: "slide", label: qsTr("Slide number") },
                { value: "blank", label: qsTr("Nothing") }
            ]
        }
    }
    SidebarRow {
        visible: sec.showsVerses && sec.side.sel.indicator_shows !== "current"
                 && sec.side.sel.indicator_shows !== "next"
        label: qsTr("Gap")
        SidebarNumber {
            objectName: "sideIndicatorGap"
            dialog: sec.dialog
            prop: "indicator_gap"
            isFloat: true
            step: 0.1
        }
    }
    SidebarRow {
        visible: sec.dialog.selSupports("clock")
        label: qsTr("24-hour")
        SidebarToggle {
            objectName: "sideClock24h"
            dialog: sec.dialog
            prop: "clock_24h"
        }
    }
    SidebarRow {
        visible: sec.dialog.selSupports("clock")
        label: qsTr("Seconds")
        SidebarToggle {
            objectName: "sideClockSeconds"
            dialog: sec.dialog
            prop: "clock_seconds"
        }
    }
}
