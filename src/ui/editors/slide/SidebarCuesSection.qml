import QtQuick
import SeventhSlide

// A Freeform text box under line control: whether it shows its slide's cues,
// and what of them. How its chords look is SidebarChordsSection's.
SidebarSection {
    id: sec
    readonly property SlideCuesSession cues: sec.dialog.edit.cues
    readonly property var cue: sec.cues.current
    visible: sec.dialog.isFreeform && sec.side.staticText && sec.cues.lineControl
    sectionId: "cues"
    title: qsTr("Cues")
    SidebarRow {
        label: qsTr("Shows cues")
        ToggleSwitch {
            objectName: "sideShowsCues"
            checked: sec.side.linkedText
            onToggled: {
                sec.dialog.endTextEdit(true)
                sec.dialog.report(sec.cues.setLinked(!checked))
            }
        }
    }
    // The picked cue's own, not the box's: the label says which verse.
    SidebarRow {
        visible: sec.side.linkedText && Number(sec.cue.chapter) > 0
        label: qsTr("Show number %1:%2").arg(Number(sec.cue.chapter)).arg(Number(sec.cue.verse))
        ToggleSwitch {
            objectName: "sideCueShowRef"
            checked: !!sec.cue.show_ref
            onToggled: {
                sec.dialog.endTextEdit(true)
                sec.dialog.report(sec.cues.setRefShown(!checked))
            }
        }
    }
    SidebarRow {
        visible: sec.side.linkedText
        label: qsTr("Upcoming lines")
        ToggleSwitch {
            objectName: "sideShowUpcoming"
            checked: !!sec.side.sel.show_upcoming
            onToggled: sec.dialog.report(sec.cues.setShowUpcoming(!checked))
        }
    }
    SidebarRow {
        visible: sec.side.linkedText && !!sec.side.sel.show_upcoming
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
        visible: sec.side.linkedText && !!sec.side.sel.show_upcoming
        label: qsTr("Upcoming lines size")
        SidebarNumber {
            objectName: "sideUpcomingSize"
            dialog: sec.dialog
            prop: "upcoming_font_size"
        }
    }
    SidebarRow {
        visible: sec.side.linkedText && !!sec.side.sel.show_upcoming
        label: qsTr("Upcoming lines style")
        SidebarStyle {
            objectName: "sideUpcomingStyle"
            dialog: sec.dialog
            prefix: "upcoming_"
        }
    }
    SidebarRow {
        visible: sec.side.linkedText
        label: qsTr("Chords over words")
        SidebarToggle {
            objectName: "sideCueChords"
            dialog: sec.dialog
            prop: "show_chords"
        }
    }
}
