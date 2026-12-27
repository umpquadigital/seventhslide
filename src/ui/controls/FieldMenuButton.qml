import QtQuick
import SeventhSlide

// The button fused to the right end of a field, which opens a menu that goes
// with the field. ``lit`` fills it blue: what its menu sets is on. The owner gives
// its menu this as ``anchorItem``, and opens it on ``clicked``.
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

    readonly property color _ink: button.lit ? Style.textOnAccent : Style.iconIdle

    anchors.right: parent.right
    anchors.top: parent.top
    anchors.bottom: parent.bottom
    anchors.margins: 1
    width: face.implicitWidth + 16
    color: button.lit ? Style.accent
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
        ink: button.lit ? Style.textOnAccent : Style.focusEdge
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
        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            side: 12
            source: Icons.url(button.icon, button._ink, 2)
        }
        Text {
            visible: button.label.length > 0
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, 90)
            text: button.label
            textFormat: Text.PlainText
            color: button._ink
            font.pixelSize: Style.fontBody
            elide: Text.ElideRight
        }
        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            side: 8
            source: Icons.url("caret", button._ink)
        }
    }
    ClickArea {
        id: area
        onPressed: button.pressed()
        onClicked: button.clicked()
    }
}
