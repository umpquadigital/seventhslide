import QtQuick
import SeventhSlide

// A theme's passage box: its verse numbers and how its verses break into slides.
SidebarSection {
    id: sec
    visible: sec.dialog.selBinding === "bible_text"
    sectionId: "verses"
    title: qsTr("Verses")
    SidebarRow {
        label: qsTr("Verse numbers")
        SidebarToggle {
            dialog: sec.dialog
            prop: "verse_numbers"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Font")
        FontField {
            compact: true
            objectName: "sideVerseFont"
            width: 130
            session: sec.dialog.session
            value: sec.side.sel.verse_font_family
            onPicked: function (v) { sec.dialog.setProp("verse_font_family", v) }
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Size")
        SidebarNumber {
            dialog: sec.dialog
            prop: "verse_font_size"
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Style")
        SidebarStyle {
            dialog: sec.dialog
            prefix: "verse_font_"
            parts: ["bold", "italic"]
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Color")
        SidebarColor {
            dialog: sec.dialog
            prop: "verse_color"
            letter: "A"
            dialogTitle: qsTr("Citation color")
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Placing")
        SidebarChoice {
            dialog: sec.dialog
            prop: "verse_valign"
            options: [
                { value: "super", label: qsTr("Raised") },
                { value: "middle", label: qsTr("Middle") },
                { value: "baseline", label: qsTr("Baseline") }
            ]
        }
    }
    SidebarRow {
        visible: !!sec.side.sel.verse_numbers
        label: qsTr("Gap")
        SidebarNumber {
            dialog: sec.dialog
            prop: "verse_margin_right_pct"
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        label: qsTr("Run on verses")
        SidebarToggle {
            dialog: sec.dialog
            from: "setting"
            prop: "bible_fluid_verses"
        }
    }
    SidebarRow {
        visible: breaks.options.length > 1
        label: qsTr("Slide breaks")
        SidebarSlideBreaks {
            id: breaks
            objectName: "sideBibleBreaks"
            dialog: sec.dialog
        }
    }
    SidebarRow {
        visible: breaks.mode === "output"
        label: qsTr("Output")
        SidebarChoice {
            objectName: "sideBibleBreaksOutput"
            dialog: sec.dialog
            from: "setting"
            prop: "slide_breaks_from"
            fieldWidth: 130
            options: breaks.outputs
        }
    }
}
