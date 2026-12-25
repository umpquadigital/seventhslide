import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A GroupRow that shows or hides the rows after it ("Advanced"): its label,
// and a chevron pointing down while ``open``. It lights up under the pointer
// and emits ``clicked``, for Space and Return too. The caller keeps ``open``
// and turns it over in ``onClicked``.
GroupRow {
    id: row
    property string label: ""
    property bool open: false
    signal clicked()

    color: area.containsMouse ? Style.groupHover : "transparent"

    Accessible.role: Accessible.Button
    Accessible.name: row.label
    Accessible.description: row.open ? qsTr("Open") : qsTr("Closed")
    Accessible.focusable: row.activeFocusOnTab
    Accessible.onPressAction: {
        if (row.enabled)
            row.clicked()
    }
    activeFocusOnTab: Modals.tabReaches(row)
    Keys.forwardTo: [ring]

    // Over the whole row: what is declared inside goes into its layout.
    data: [
        FocusRing {
            id: ring
            onPressed: row.clicked()
        },
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: row.clicked()
            // A double click is one click: it does not shut what it opened.
            onDoubleClicked: {}
        }
    ]

    Text {
        Layout.fillWidth: true
        text: row.label
        color: Style.text
        font.pixelSize: Style.fontBody
    }
    Image {
        Layout.preferredWidth: 10
        Layout.preferredHeight: 10
        rotation: row.open ? 0 : -90
        source: Icons.url("chevronDown", Style.chevronInk, 2.5)
        sourceSize: Qt.size(10, 10)
    }
}
