import QtQuick
import SeventhSlide

// How a text box's words scroll through it.
SidebarSection {
    id: sec
    visible: sec.side.staticText && !sec.side.linkedText
    sectionId: "scroll"
    title: qsTr("Scrolling")

    readonly property bool sideways: sec.side.sel.scroll_direction === "left"
                                     || sec.side.sel.scroll_direction === "right"

    SidebarToggleRow {
        label: qsTr("Scroll text")
        controlName: "sideScroll"
        dialog: sec.dialog
        prop: "scroll"
    }
    SidebarChoiceRow {
        visible: sec.side.scrolls
        label: qsTr("Direction")
        controlName: "sideScrollDirection"
        dialog: sec.dialog
        prop: "scroll_direction"
        options: [
            { value: "left", label: qsTr("Left") },
            { value: "right", label: qsTr("Right") },
            { value: "up", label: qsTr("Up") },
            { value: "down", label: qsTr("Down") }
        ]
    }
    SidebarNumberRow {
        visible: sec.side.scrolls
        label: qsTr("Speed")
        controlName: "sideScrollSpeed"
        dialog: sec.dialog
        prop: "scroll_speed"
        unit: "px/s"
        step: 10
    }
    SidebarChoiceRow {
        visible: sec.side.scrolls
        label: qsTr("Starts")
        controlName: "sideScrollStart"
        dialog: sec.dialog
        prop: "scroll_start"
        options: [
            { value: "outside", label: qsTr("Off the edge") },
            { value: "inside", label: qsTr("In the box") }
        ]
    }
    SidebarToggleRow {
        visible: sec.side.scrolls
        label: qsTr("Repeat")
        controlName: "sideScrollRepeat"
        dialog: sec.dialog
        prop: "scroll_repeat"
    }
    SidebarNumberRow {
        visible: sec.side.scrolls && !!sec.side.sel.scroll_repeat
        label: qsTr("Space between repeats")
        controlName: "sideScrollDistance"
        dialog: sec.dialog
        prop: "scroll_distance"
        unit: "px"
        step: 10
    }
    SidebarRow {
        visible: sec.side.scrolls && sec.sideways
        label: qsTr("Separator")
        DialogField {
            objectName: "sideScrollSeparator"
            width: 110
            text: String(sec.side.sel.scroll_separator)
            onCommitted: function (v) {
                if (v !== sec.side.sel.scroll_separator)
                    sec.dialog.setProp("scroll_separator", v)
            }
        }
    }
}
