import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A column's name on a TableHeaderBar. A ``sortable`` one brightens under the
// pointer and emits ``clicked``; the column the table is ``sorted`` by shows a
// chevron, up when ``ascending``. A ``centered`` name sits over the middle of
// its column, as a column of check boxes does.
Item {
    id: head
    property string label: ""
    property bool centered: false
    property bool sortable: false
    property bool sorted: false
    property bool ascending: true
    signal clicked()

    Accessible.role: Accessible.ColumnHeader
    Accessible.name: head.label
    Accessible.description: !head.sorted ? "" : head.ascending ? qsTr("Sorted, ascending")
                                                               : qsTr("Sorted, descending")
    Accessible.focusable: head.activeFocusOnTab
    Accessible.onPressAction: {
        if (head.sortable)
            head.clicked()
    }
    activeFocusOnTab: head.sortable && Modals.tabReaches(head)
    Keys.forwardTo: [ring]

    FocusRing {
        id: ring
        onPressed: head.clicked()
    }

    readonly property color ink: headArea.containsMouse && head.sortable ? Style.textBright
                                                                         : Style.textSoft

    Layout.fillHeight: true
    implicitWidth: labelRow.implicitWidth + 20

    Row {
        id: labelRow
        x: head.centered ? Math.round((head.width - labelRow.width) / 2) : 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: head.label
            color: head.ink
            font.pixelSize: Style.fontBody
            font.bold: true
        }
        Image {
            visible: head.sorted
            anchors.verticalCenter: parent.verticalCenter
            width: 10
            height: 10
            rotation: head.ascending ? 180 : 0
            source: Icons.url("chevronDown", head.ink, 2.5)
            sourceSize: Qt.size(10, 10)
        }
    }
    MouseArea {
        id: headArea
        anchors.fill: parent
        enabled: head.sortable
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        // Takes the focus from a cell open for editing, which keeps its edit.
        onPressed: headArea.forceActiveFocus()
        onClicked: head.clicked()
    }
}
