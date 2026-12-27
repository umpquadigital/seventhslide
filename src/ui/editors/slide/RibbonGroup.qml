import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One group on the ribbon: its controls in two rows, a hairline before it.
// No heading: a control's icon, label or tooltip says what it is. ``row1``
// and ``row2`` take the controls; a group with one row leaves ``row2`` empty.
Item {
    id: group
    /// Controls on the top row, and the bottom row.
    property alias row1: top.data
    property alias row2: bottom.data
    /// A control as tall as both rows (a gallery), before them.
    property alias tall: tallSlot.data
    /// The hairline's width: the first group shown on its tab has none.
    readonly property int rule: group.Positioner.isFirstItem ? 0 : 1

    implicitWidth: column.x + column.implicitWidth + Style.ribbonGroupPad
    implicitHeight: column.implicitHeight
    height: parent ? parent.height : implicitHeight

    Rectangle {
        width: group.rule
        height: parent.height
        color: Style.border
    }
    Row {
        id: tallSlot
        x: group.rule + Style.ribbonGroupPad
        spacing: 6
        height: Style.ribbonTallH
    }
    ColumnLayout {
        id: column
        x: group.rule + Style.ribbonGroupPad + tallSlot.implicitWidth + (tallSlot.children.length > 0 ? 8 : 0)
        height: parent.height
        spacing: Style.ribbonRowGap
        Row {
            id: top
            spacing: Style.ribbonSpacing
            Layout.preferredHeight: Style.ribbonH
            Layout.alignment: Qt.AlignLeft | Qt.AlignTop
        }
        Row {
            id: bottom
            spacing: Style.ribbonSpacing
            visible: children.length > 0
            Layout.preferredHeight: Style.ribbonH
            Layout.alignment: Qt.AlignLeft | Qt.AlignTop
        }
    }
}
