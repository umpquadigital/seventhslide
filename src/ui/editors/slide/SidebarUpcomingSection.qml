import QtQuick
import SeventhSlide

// A theme's upcoming lines box: which lines still to come it shows, and its
// words matched to the lyrics box's once, on request.
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.upcoming
    dialog: sec.side.dialog
    sectionId: "upcoming"
    title: qsTr("Upcoming lines")
    SidebarRow {
        label: qsTr("Shows")
        SidebarChoice {
            objectName: "sideUpcomingShows"
            dialog: sec.dialog
            prop: "next_shows"
            fieldWidth: 130
            options: [
                { value: "next_slide", label: qsTr("Next slide") },
                { value: "next_lines", label: qsTr("Next lines") }
            ]
        }
    }
    SidebarRow {
        visible: sec.side.sel.next_shows === "next_lines"
        label: qsTr("Lines")
        SidebarNumber {
            objectName: "sideUpcomingCount"
            dialog: sec.dialog
            prop: "next_count"
        }
    }
    SidebarRow {
        label: qsTr("Look")
        AppButton {
            objectName: "sideMatchLyrics"
            size: "compact"
            label: qsTr("Match lyrics box")
            onClicked: sec.dialog.report(sec.dialog.edit.theme.matchBodyType())
        }
    }
}
