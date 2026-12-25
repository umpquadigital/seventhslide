import QtQuick
import SeventhSlide

// The button fused to the right end of a field, inside its edge, which opens a
// menu that goes with the field: a glyph, a caret, and a line between it and
// the field. ``lit`` tints it (what its menu sets is on), and ``label`` says
// what is set. The owner gives its menu this as ``anchorItem``, opens it on
// ``clicked``, and says whether it is showing with ``open``.
Rectangle {
    id: button

    /// A glyph from the table.
    property string icon: ""
    /// What the menu has set, after the glyph; none when empty.
    property string label: ""
    /// What it opens, to a screen reader.
    property string accessibleName: ""
    property bool lit: false
    /// Its menu is showing.
    property bool open: false
    readonly property bool hovered: area.containsMouse
    signal pressed()
    signal clicked()

    readonly property color _ink: button.lit ? Style.onGlyph : Style.iconIdle

    anchors.right: parent.right
    anchors.top: parent.top
    anchors.bottom: parent.bottom
    anchors.margins: 1
    width: face.implicitWidth + 16
    color: button.lit ? Style.onTint
         : (button.hovered || button.open ? Style.btnNeutralHoverTop : "transparent")
    Accessible.role: Accessible.Button
    Accessible.name: button.accessibleName
    Accessible.description: button.label
    Accessible.focusable: button.activeFocusOnTab
    Accessible.onPressAction: {
        if (button.enabled)
            button.clicked()
    }
    activeFocusOnTab: Modals.tabReaches(button)
    Keys.forwardTo: [ring]
    FocusRing {
        id: ring
        onPressed: button.clicked()
    }

    Rectangle {
        width: 1
        height: parent.height
        color: Style.controlEdge
    }
    Row {
        id: face
        anchors.centerIn: parent
        spacing: 5
        opacity: button.enabled ? 1 : Style.offOpacity
        Image {
            anchors.verticalCenter: parent.verticalCenter
            width: 12
            height: 12
            source: Icons.url(button.icon, button._ink, 2)
            sourceSize: Qt.size(12, 12)
        }
        Text {
            visible: button.label.length > 0
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, 90)
            text: button.label
            textFormat: Text.PlainText
            color: Style.onInk
            font.pixelSize: Style.fontBody
            elide: Text.ElideRight
        }
        Image {
            anchors.verticalCenter: parent.verticalCenter
            width: 8
            height: 8
            source: Icons.url("caret", button._ink)
            sourceSize: Qt.size(8, 8)
        }
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onPressed: button.pressed()
        onClicked: button.clicked()
    }
}
