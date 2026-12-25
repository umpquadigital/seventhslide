import QtQuick
import SeventhSlide

// A search field fused with a filter button at its right end: the button is a
// tag glyph, tinted while ``filtering``, showing ``filterLabel`` (what is
// filtered by: TagFilterMenu's ``summary``) when there is one. ``filterClicked`` asks the owner to
// open its filter menu, anchored on ``filterButton``. Callers bind ``text``
// and write it back from ``edited``; ``escaped`` fires on Escape.
Rectangle {
    id: field
    property string text: ""
    property string placeholder: qsTr("Search")
    property bool filtering: false
    property string filterLabel: ""
    /// Its filter menu is showing: the button stays lit.
    property bool menuOpen: false
    readonly property alias inputFocused: input.activeFocus
    readonly property alias filterButton: filterButton
    signal edited(string value)
    signal escaped()
    signal filterClicked()

    function blur() {
        input.deselect()
        input.focus = false
    }

    implicitWidth: Style.fieldLongW
    implicitHeight: Style.controlH
    radius: Style.radiusSmall
    color: input.activeFocus ? Style.fieldFaceFocus : Style.fieldFace
    border.color: input.activeFocus ? Style.focusEdge
                : (fieldHover.hovered ? Style.controlEdgeHover : Style.controlEdge)
    clip: true

    HoverHandler {
        id: fieldHover
    }

    // The I-beam over the search part (TextInput sets no cursor of its own),
    // and a click on its margin or magnifier puts the caret in the field
    // rather than falling through to whatever is under it.
    MouseArea {
        anchors.left: parent.left
        anchors.right: filterButton.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        cursorShape: Qt.IBeamCursor
        onPressed: input.forceActiveFocus()
    }

    Image {
        id: glyph
        x: 9
        anchors.verticalCenter: parent.verticalCenter
        width: 12
        height: 12
        source: Icons.url("search", Style.fieldPlaceholder, 2)
        sourceSize: Qt.size(12, 12)
    }
    TextInput {
        id: input
        anchors.left: glyph.right
        anchors.leftMargin: 7
        anchors.right: filterButton.left
        anchors.rightMargin: 6
        // The field's full height, so a press above or below the words
        // still places the caret.
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        verticalAlignment: TextInput.AlignVCenter
        color: Style.text
        font.pixelSize: Style.fontBody
        selectByMouse: true
        clip: true
        text: field.text
        activeFocusOnTab: Modals.tabReaches(input)
        onTextChanged: if (text !== field.text) field.edited(text)
        Keys.onEscapePressed: field.escaped()
        Text {
            anchors.fill: parent
            verticalAlignment: Text.AlignVCenter
            visible: !input.text.length && !input.activeFocus
            text: field.placeholder
            color: Style.fieldPlaceholder
            font.pixelSize: Style.fontBody
        }
    }
    FieldMenuButton {
        id: filterButton
        icon: "tag"
        label: field.filterLabel
        accessibleName: qsTr("Filter by tag")
        lit: field.filtering
        open: field.menuOpen
        onClicked: field.filterClicked()
    }
}
