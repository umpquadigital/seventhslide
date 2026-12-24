import QtQuick
import SeventhSlide

// A theme element: which slides show it, and whether it stays up on a blank.
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has && sec.dialog.isTextTheme
    dialog: sec.side.dialog
    sectionId: "slides"
    title: qsTr("Shown on")
    SidebarRow {
        label: qsTr("Slides")
        SidebarChoice {
            objectName: "sideRule"
            dialog: sec.dialog
            prop: "rule"
            fieldWidth: 130
            options: [
                { value: "all", label: qsTr("Every slide") },
                { value: "first", label: qsTr("The first N") },
                { value: "last", label: qsTr("The last N") },
                { value: "except_first", label: qsTr("All but the first N") },
                { value: "except_last", label: qsTr("All but the last N") }
            ]
        }
    }
    SidebarRow {
        visible: String(sec.side.sel.rule) !== "all"
        label: qsTr("N")
        SidebarNumber {
            objectName: "sideRuleCount"
            dialog: sec.dialog
            prop: "count"
        }
    }
    // Ties an element to the song's "Display copyright" toggle.
    SidebarRow {
        visible: sec.dialog.songContext
        label: qsTr("Only when")
        SidebarChoice {
            objectName: "sideShowWhen"
            dialog: sec.dialog
            prop: "show_when"
            fieldWidth: 150
            options: [
                { value: "always", label: qsTr("Always") },
                { value: "song_copyright", label: qsTr("The song shows copyright") }
            ]
        }
    }
    SidebarRow {
        visible: sec.dialog.selSupports("ignore_blank")
        label: qsTr("Ignore Blank")
        SidebarToggle {
            objectName: "sideIgnoreBlank"
            dialog: sec.dialog
            prop: "ignore_blank"
        }
    }
}
