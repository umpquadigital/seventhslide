import QtQuick
import SeventhSlide

// A theme's upcoming lines box: which lines (a passage's verses) still to
// come it shows.
SidebarSection {
    id: sec
    readonly property bool bible: sec.dialog.themeContext === "bible"
    visible: sec.dialog.selBinding === "upcoming"
    sectionId: "upcoming"
    title: qsTr("Upcoming lines")
    SidebarChoiceRow {
        label: qsTr("Shows")
        controlName: "sideUpcomingShows"
        dialog: sec.dialog
        prop: "next_shows"
        fieldWidth: 130
        options: [
            { value: "next_slide", label: qsTr("Next slide") },
            { value: "next_lines", label: sec.bible ? qsTr("Next verses") : qsTr("Next lines") }
        ]
    }
    SidebarNumberRow {
        visible: sec.side.sel.next_shows === "next_lines"
        label: sec.bible ? qsTr("Verses") : qsTr("Lines")
        controlName: "sideUpcomingCount"
        dialog: sec.dialog
        prop: "next_count"
    }
}
