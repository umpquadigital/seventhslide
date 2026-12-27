import QtQuick
import SeventhSlide

// A search field fused with a filter button at its right end: the button is a
// tag glyph, tinted while ``filtering``, showing ``filterLabel`` (what is
// filtered by: TagFilterMenu's ``summary``) when there is one. ``filterClicked`` asks the owner to
// open its filter menu, anchored on ``filterButton``. Callers bind ``text``
// and write it back from ``edited``; ``escaped`` fires on Escape, which leaves
// the field.
SearchField {
    id: field
    property bool filtering: false
    property string filterLabel: ""
    /// Its filter menu is showing: the button stays lit.
    property bool menuOpen: false
    readonly property alias filterButton: filterButton
    signal filterClicked()

    rightInset: filterButton.width + 7
    implicitWidth: Style.fieldLongW
    placeholder: qsTr("Search")
    clip: true

    // Under the words: a press on the magnifier or a margin puts the caret in
    // the field rather than falling through to whatever is under it.
    MouseArea {
        z: -1
        anchors.fill: parent
        cursorShape: Qt.IBeamCursor
        onPressed: field.focusInput()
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
