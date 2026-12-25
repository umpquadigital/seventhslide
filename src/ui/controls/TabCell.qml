import QtQuick
import SeventhSlide

// One tab of a strip, underlined while it is open: PanelTabStrip's, and the
// slide editor's ribbon's.
Item {
    id: tabCell
    required property string title
    required property bool active
    required property int fontSize
    /// The room on each side of the title.
    required property real sidePad
    signal clicked()

    implicitWidth: label.implicitWidth + 2 * tabCell.sidePad

    Accessible.role: Accessible.PageTab
    Accessible.name: tabCell.title
    Accessible.focusable: false
    Accessible.selectable: true
    Accessible.selected: tabCell.active
    Accessible.onPressAction: {
        if (tabCell.enabled)
            tabCell.clicked()
    }

    Rectangle {
        anchors.fill: parent
        color: hover.containsMouse && !tabCell.active ? Style.tabHoverBg : "transparent"
    }
    Text {
        id: label
        anchors.fill: parent
        anchors.leftMargin: tabCell.sidePad
        anchors.rightMargin: tabCell.sidePad
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        text: tabCell.title
        color: tabCell.active ? Style.text
             : (hover.containsMouse ? Style.textHover : Style.textMuted)
        font.pixelSize: tabCell.fontSize
        font.bold: tabCell.active
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 2
        color: tabCell.active ? Style.accent : "transparent"
    }
    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: tabCell.clicked()
    }
}
