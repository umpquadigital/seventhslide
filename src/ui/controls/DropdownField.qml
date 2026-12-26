import QtQuick
import SeventhSlide
import "../js/RowLabels.js" as RowLabels

// A field that opens a dropdown: the current choice and a chevron, in the
// field face. The caller owns the menu: it opens and closes it on
// ``clicked`` and says whether it is showing with ``open``, which edges the
// field in focus blue and turns the chevron. Switched off, it fades and
// ignores the pointer. With ``placeholder`` the text is a stand-in ("Nothing",
// "No service open") and drawn as one. A ``detail`` is said quietly at the
// right, as a menu item's shortcut is (a size beside its name). Not
// ``pickable``, there is nothing to choose: it only shows its text. Tab reaches
// it, and Space, Return or Down is a click. A FieldMenuButton declared inside
// it is fused to its right end, given its width as ``endRoom``.
Rectangle {
    id: field

    /// The current choice, as the field shows it.
    property string text: ""
    /// A glyph from the table before the text; none when empty.
    property string icon: ""
    /// More about the choice, quiet, before the chevron; none when empty.
    property string detail: ""
    /// ``text`` stands in for a choice not made yet.
    property bool placeholder: false
    /// The choice's size (the ribbon's is larger).
    property int fontSize: Style.fontBody
    /// The choice's ink, and whether it is set in the fixed-width face (an
    /// address).
    property color textColor: field.placeholder ? Style.fieldPlaceholder : Style.text
    property bool mono: false
    /// There is a choice to make: the chevron shows, and the field takes
    /// the pointer.
    property bool pickable: true
    /// Its owner has a text input in the place of the choice and the chevron.
    property bool typed: false
    /// Its menu is showing.
    property bool open: false
    /// The room at its right end a button fused to it takes: the choice and
    /// the chevron end before it, and a click there is not the field's.
    property real endRoom: 0
    /// What is chosen, to a screen reader: unless given, its form row's label,
    /// and with neither, the choice itself names it.
    property string accessibleName: RowLabels.of(field)
    signal pressed()
    signal clicked()

    Accessible.role: field.pickable ? Accessible.ComboBox : Accessible.StaticText
    Accessible.name: field.accessibleName.length ? field.accessibleName : field.text
    Accessible.description: [field.accessibleName.length ? field.text : "", field.detail]
                                .filter(said => said.length).join(", ")
    Accessible.focusable: field.activeFocusOnTab
    Accessible.onPressAction: {
        if (field.enabled && field.pickable)
            field.clicked()
    }
    activeFocusOnTab: field.pickable && Modals.tabReaches(field)
    Keys.forwardTo: [ring]
    Keys.onDownPressed: function (event) {
        event.accepted = ring.shown
        if (ring.shown)
            field.clicked()
    }

    FocusRing {
        id: ring
        onPressed: field.clicked()
    }

    implicitWidth: Style.fieldLongW
    implicitHeight: Style.controlH
    radius: Style.radiusSmall
    color: Style.fieldFace
    border.color: field.open ? Style.focusEdge
                : (fieldHover.hovered ? Style.controlEdgeHover : Style.controlEdge)
    opacity: field.enabled ? 1 : Style.offOpacity

    // The whole field's, a button fused to it with it.
    HoverHandler {
        id: fieldHover
        enabled: field.pickable
    }

    Image {
        id: glyph
        visible: field.icon.length > 0
        x: 9
        anchors.verticalCenter: parent.verticalCenter
        width: visible ? 12 : 0
        height: 12
        source: visible ? Icons.url(field.icon, Style.text, 2) : ""
        sourceSize: Qt.size(12, 12)
    }
    Text {
        visible: !field.typed
        anchors.left: glyph.visible ? glyph.right : parent.left
        anchors.right: detailText.visible ? detailText.left
                       : chevron.visible ? chevron.left : parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: glyph.visible ? 6 : 9
        anchors.rightMargin: detailText.visible ? 8 : chevron.visible ? 6 : 9 + field.endRoom
        text: field.text
        textFormat: Text.PlainText
        color: field.textColor
        font.pixelSize: field.fontSize
        font.family: field.mono ? Platform.monoFamily : Application.font.family
        elide: Text.ElideRight
    }
    Text {
        id: detailText
        visible: field.detail.length > 0
        anchors.right: chevron.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: field.detail
        color: Style.textFaint
        font.pixelSize: Style.fontSmall
    }
    Image {
        id: chevron
        visible: field.pickable && !field.typed
        anchors.right: parent.right
        anchors.rightMargin: 9 + field.endRoom
        anchors.verticalCenter: parent.verticalCenter
        width: 10
        height: 10
        rotation: field.open ? 180 : 0
        source: Icons.url("chevronDown", Style.chevronInk, 2.5)
        sourceSize: Qt.size(10, 10)
    }
    MouseArea {
        anchors.fill: parent
        anchors.rightMargin: field.endRoom
        enabled: field.pickable
        cursorShape: Qt.PointingHandCursor
        onPressed: field.pressed()
        onClicked: field.clicked()
    }
}
