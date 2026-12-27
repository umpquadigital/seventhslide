import QtQuick
import SeventhSlide

// Chords (a linked box with them, or a theme's lyrics box)
SidebarSection {
    id: sec
    visible: (sec.side.type === "text" && !!sec.side.sel.cue_linked && !!sec.side.sel.show_chords) || sec.side.lyrics
    sectionId: "chords"
    title: qsTr("Chords")
    SidebarToggleRow {
        visible: sec.side.lyrics
        label: qsTr("Show chords")
        controlName: "sideShowChords"
        dialog: sec.dialog
        prop: "show_chords"
    }
    // For a musicians' screen: the shapes played with the song's
    // capo, rather than the chords it sounds in.
    SidebarChoiceRow {
        visible: sec.side.lyrics
        label: qsTr("Chords for")
        controlName: "sideChordShapes"
        dialog: sec.dialog
        prop: "chord_shapes"
        fieldWidth: 130
        options: [
            { value: "sounding", label: qsTr("The key played") },
            { value: "capo", label: qsTr("Capo shapes") }
        ]
    }
    SidebarNumberRow {
        label: qsTr("Size")
        controlName: "sideChordSize"
        dialog: sec.dialog
        prop: "chord_size_pct"
        unit: "%"
        step: 5
    }
    SidebarNumberRow {
        label: qsTr("Gap")
        dialog: sec.dialog
        prop: "chord_gap_pct"
        unit: "%"
        step: 5
    }
    SidebarRow {
        label: qsTr("Color")
        SidebarColor {
            dialog: sec.dialog
            prop: "chord_color"
            icon: "lineColor"
            dialogTitle: qsTr("Chord color")
        }
    }
}
