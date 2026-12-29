import QtQuick
import SeventhSlide

SidebarSection {
    id: sec
    /// An indicator that names verses, not only the slide's number.
    readonly property bool showsVerses: sec.side.type === "indicator"
                                        && sec.side.sel.indicator_shows !== "slide_number"
    visible: sec.side.textLike && sec.side.type !== "table"
    sectionId: "text"
    title: qsTr("Text options")
    SidebarNumberRow {
        visible: sec.dialog.selSupports("runs")
        label: qsTr("Line spacing")
        dialog: sec.dialog
        from: "paragraph"
        prop: "line_height"
        isFloat: true
        step: 0.05
    }
    SidebarNumberRow {
        visible: sec.dialog.selSupports("runs")
        label: qsTr("Tracking")
        dialog: sec.dialog
        prop: "letter_spacing"
        isFloat: true
        step: 0.5
    }
    // Shown in capitals or small letters, kept as typed. Chords keep theirs.
    SidebarChoiceRow {
        label: qsTr("Case")
        controlName: "sideTextCase"
        dialog: sec.dialog
        prop: "text_case"
        options: [
            { value: "none", label: qsTr("As typed") },
            { value: "upper", label: qsTr("UPPERCASE") },
            { value: "lower", label: qsTr("lowercase") }
        ]
    }
    SidebarNumberRow {
        visible: sec.dialog.selSupports("runs")
        label: qsTr("Line gap")
        controlName: "sideLineGap"
        dialog: sec.dialog
        prop: "line_gap"
        unit: "px"
    }
    // Paragraphs: a text box's own; a theme's body box takes the margins.
    SidebarNumberRow {
        visible: sec.side.staticText
        label: qsTr("Space before")
        controlName: "sideSpaceBefore"
        dialog: sec.dialog
        from: "paragraph"
        prop: "space_before"
        unit: "px"
    }
    SidebarNumberRow {
        visible: sec.side.staticText
        label: qsTr("Space after")
        controlName: "sideSpaceAfter"
        dialog: sec.dialog
        from: "paragraph"
        prop: "space_after"
        unit: "px"
    }
    SidebarNumberRow {
        visible: sec.side.staticText
        label: qsTr("First-line indent")
        controlName: "sideIndent"
        dialog: sec.dialog
        from: "paragraph"
        prop: "indent"
        unit: "px"
    }
    SidebarToggleRow {
        visible: sec.dialog.selSupports("shrink") && !sec.side.scrolls
        label: qsTr("Shrink text to fit")
        controlName: "sideShrinkToFit"
        dialog: sec.dialog
        prop: "shrink_to_fit"
    }
    SidebarToggleRow {
        visible: sec.dialog.selSupports("grow") && !sec.side.scrolls
        label: qsTr("Grow text to fit")
        controlName: "sideGrowToFit"
        dialog: sec.dialog
        prop: "grow_to_fit"
    }
    // The words set in columns, side by side, each filled in turn.
    SidebarRow {
        visible: sec.side.staticText && !sec.side.linkedText && !sec.side.scrolls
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
    SidebarPairRow {
        visible: sec.side.type === "text"
        label: qsTr("Margins")
        dialog: sec.dialog
        props: ["margin_left", "margin_right"]
        labels: ["L", "R"]
    }
    SidebarPairRow {
        visible: sec.side.type === "text"
        label: ""
        rowLabel: qsTr("Margins")
        dialog: sec.dialog
        props: ["margin_top", "margin_bottom"]
        labels: ["T", "B"]
    }
    SidebarChoiceRow {
        visible: sec.side.type === "indicator"
        label: qsTr("Shows")
        controlName: "sideIndicatorShows"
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
    SidebarChoiceRow {
        visible: sec.showsVerses
        label: qsTr("Written as")
        controlName: "sideIndicatorLabel"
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
    SidebarChoiceRow {
        // Unused by a theme set to All verses, which shows the whole order on
        // every slide.
        visible: sec.showsVerses
                 && !(sec.dialog.isTheme && sec.side.sel.indicator_shows === "all")
        label: qsTr("With no verse")
        controlName: "sideIndicatorFallback"
        dialog: sec.dialog
        prop: "indicator_fallback"
        options: [
            { value: "slide", label: qsTr("Slide number") },
            { value: "blank", label: qsTr("Nothing") }
        ]
    }
    SidebarNumberRow {
        visible: sec.showsVerses && sec.side.sel.indicator_shows !== "current"
                 && sec.side.sel.indicator_shows !== "next"
        label: qsTr("Gap")
        controlName: "sideIndicatorGap"
        dialog: sec.dialog
        prop: "indicator_gap"
        isFloat: true
        step: 0.1
    }
}
