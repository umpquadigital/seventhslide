import QtQuick
import SeventhSlide

// A sidebar row with one SidebarNumber in it, set through the row.
SidebarRow {
    id: row
    required property SlideEditState dialog
    required property string prop
    property alias controlName: number.objectName
    property alias from: number.from
    property alias unit: number.unit
    property alias step: number.step
    property alias isFloat: number.isFloat
    property alias percent: number.percent
    property alias minValue: number.minValue

    SidebarNumber {
        id: number
        dialog: row.dialog
        prop: row.prop
    }
}
