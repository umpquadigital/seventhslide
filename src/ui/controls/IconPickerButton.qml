import QtQuick
import SeventhSlide

// A row's icon choice in a form (an output's): a button showing the current
// glyph and a caret, opening a grid of glyphs lined up with the button's right
// edge. ``icons`` are glyph ids (a stack's list, an output's). In a table's
// cell, IconPickerCell is the same choice without the button's face.
AppButton {
    id: button
    property var icons: []
    property string current: ""
    signal picked(string id)

    hint: qsTr("Icon")
    size: "control"
    splitMenu: true
    menuOpen: grid.visible
    iconSource: Icons.url(button.current, button.ink, 2)
    onClicked: grid.visible ? grid.close() : grid.openAt()
    onMenuClicked: grid.visible ? grid.close() : grid.openAt()

    IconGridMenu {
        id: grid
        anchorItem: button
        icons: button.icons
        current: button.current
        onPicked: function (id) { button.picked(id) }
    }
}
