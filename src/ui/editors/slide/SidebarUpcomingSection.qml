import QtQuick
import SeventhSlide

// A theme's upcoming lines box: which lines (a passage's verses) still to
// come it shows, and its words matched to the lyrics or Bible box's once, on
// request.
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    readonly property bool bible: sec.dialog.themeContext === "bible"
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
                { value: "next_lines", label: sec.bible ? qsTr("Next verses") : qsTr("Next lines") }
            ]
        }
    }
    SidebarRow {
        visible: sec.side.sel.next_shows === "next_lines"
        label: sec.bible ? qsTr("Verses") : qsTr("Lines")
        SidebarNumber {
            objectName: "sideUpcomingCount"
            dialog: sec.dialog
            prop: "next_count"
        }
    }
    SidebarRow {
        label: qsTr("Look")
        AppButton {
            objectName: "sideMatchBody"
            size: "compact"
            label: sec.bible ? qsTr("Match Bible box") : qsTr("Match lyrics box")
            onClicked: sec.dialog.report(sec.dialog.edit.theme.matchBodyType())
        }
    }
}
