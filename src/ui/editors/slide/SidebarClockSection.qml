import QtQuick
import SeventhSlide

// A clock: the time of day, or a timer it counts with: which one, and what
// it does at the end.
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has && sec.dialog.selSupports("clock")
    dialog: sec.side.dialog
    sectionId: "clock"
    title: qsTr("Clock")

    readonly property bool showsTimer: sec.visible && sec.dialog.sel.clock_mode === "timer"

    SidebarRow {
        label: qsTr("Shows")
        SidebarChoice {
            objectName: "sideClockMode"
            dialog: sec.dialog
            prop: "clock_mode"
            options: [
                { value: "wall_clock", label: qsTr("Time of day") },
                { value: "timer", label: qsTr("Countdown") }
            ]
        }
    }
    SidebarRow {
        visible: !sec.showsTimer
        label: qsTr("24-hour")
        SidebarToggle {
            objectName: "sideClock24h"
            dialog: sec.dialog
            prop: "clock_24h"
        }
    }
    SidebarRow {
        visible: !sec.showsTimer
        label: qsTr("Seconds")
        SidebarToggle {
            objectName: "sideClockSeconds"
            dialog: sec.dialog
            prop: "clock_seconds"
        }
    }
    SidebarRow {
        visible: sec.showsTimer
        label: qsTr("Follows")
        RibbonDropdown {
            objectName: "sideClockTimer"
            compact: true
            fieldWidth: 150
            options: sec.showsTimer ? sec.dialog.edit.objects.clockTimers : []
            value: sec.showsTimer ? sec.dialog.edit.objects.clockTimer : ""
            onPicked: function (v) { sec.dialog.report(sec.dialog.edit.objects.followTimer(v)) }
        }
    }
    SidebarRow {
        visible: sec.showsTimer
        label: qsTr("At the end")
        SidebarChoice {
            objectName: "sideClockAtEnd"
            dialog: sec.dialog
            prop: "clock_at_end"
            fieldWidth: 150
            options: [
                { value: "stop", label: qsTr("Stop") },
                { value: "hide", label: qsTr("Disappear") },
                { value: "keep_counting", label: qsTr("Go into overtime") }
            ]
        }
    }
    SidebarRow {
        visible: sec.showsTimer
        label: qsTr("Overtime color")
        SidebarColor {
            objectName: "sideClockOverColor"
            dialog: sec.dialog
            prop: "clock_over_color"
            letter: "A"
            dialogTitle: qsTr("Overtime color")
        }
    }
}
