import QtQuick
import SeventhSlide

// Chords (a linked box with them, or a theme's lyrics box)
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: (sec.side.type === "text" && !!sec.side.sel.cue_linked && !!sec.side.sel.show_chords) || sec.side.lyrics
    dialog: sec.side.dialog
    sectionId: "chords"
    title: qsTr("Chords")
    SidebarRow {
        visible: sec.side.lyrics
        label: qsTr("Show chords")
        SidebarToggle {
            objectName: "sideShowChords"
            dialog: sec.dialog
            prop: "show_chords"
        }
    }
    // For a musicians' screen: the shapes played with the song's
    // capo, rather than the chords it sounds in.
    SidebarRow {
        visible: sec.side.lyrics
        label: qsTr("Chords for")
        SidebarChoice {
            objectName: "sideChordShapes"
            dialog: sec.dialog
            prop: "chord_shapes"
            fieldWidth: 130
            options: [
                { value: "sounding", label: qsTr("The key played") },
                { value: "capo", label: qsTr("Capo shapes") }
            ]
        }
    }
    SidebarRow {
        label: qsTr("Size")
        SidebarNumber {
            objectName: "sideChordSize"
            dialog: sec.dialog
            prop: "chord_size_pct"
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        label: qsTr("Gap")
        SidebarNumber {
            objectName: "sideChordGap"
            dialog: sec.dialog
            prop: "chord_gap_pct"
            unit: "%"
            step: 5
        }
    }
    SidebarRow {
        label: qsTr("Color")
        SidebarColor {
            objectName: "sideChordColor"
            dialog: sec.dialog
            prop: "chord_color"
            icon: "lineColor"
            dialogTitle: qsTr("Chord color")
        }
    }
}
