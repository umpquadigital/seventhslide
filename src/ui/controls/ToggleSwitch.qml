import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/RowLabels.js" as RowLabels

// Bare on/off switch: the knob only, for rows that carry their own label.
// Emits ``toggled``; the caller flips ``checked``. Off (``enabled`` false),
// it fades as a switched-off control does. Tab reaches it, and Space or Return
// turns it over.
Item {
    id: sw

    property bool checked: false
    /// What it switches, to a screen reader: unless given, its form row's label.
    property string accessibleName: RowLabels.of(sw)
    signal toggled()

    Accessible.role: Accessible.CheckBox
    Accessible.name: sw.accessibleName
    Accessible.checkable: true
    Accessible.checked: sw.checked
    Accessible.focusable: sw.activeFocusOnTab
    Accessible.onPressAction: {
        if (sw.enabled)
            sw.toggled()
    }
    Accessible.onToggleAction: {
        if (sw.enabled)
            sw.toggled()
    }
    activeFocusOnTab: Modals.tabReaches(sw)
    Keys.forwardTo: [ring]

    // Clear of the switch, whose blue the outline's would be lost on.
    FocusRing {
        id: ring
        anchors.margins: -3
        radius: height / 2
        onPressed: sw.toggled()
    }

    width: 36
    height: 18
    Layout.preferredWidth: 36
    Layout.preferredHeight: 18
    Layout.alignment: Qt.AlignVCenter
    // Faded while it alone is off; inside something off, fading is that one's.
    opacity: enabled || !parent || !parent.enabled ? 1 : Style.offOpacity

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: sw.checked ? Style.accent : Style.toggleOff
        border.color: sw.checked ? Style.accent : Style.toggleOffEdge
        Rectangle {
            width: 14
            height: 14
            radius: height / 2
            x: sw.checked ? parent.width - width - 2 : 2
            y: 2
            color: Style.knob
        }
    }
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: sw.toggled()
    }
}
