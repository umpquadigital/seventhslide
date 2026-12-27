pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// A sidebar row of two SidebarNumbers, each with a short label before it.
SidebarRow {
    id: row
    required property SlideEditState dialog
    required property var props
    required property var labels
    property bool percent: false
    property int fieldWidth: 56

    component Field: SidebarNumber {
        id: field
        required property int at
        objectName: "side_" + field.prop
        dialog: row.dialog
        prop: row.props[field.at]
        label: row.labels[field.at]
        percent: row.percent
        fieldWidth: row.fieldWidth
    }
    Field { at: 0 }
    Field { at: 1 }
}
