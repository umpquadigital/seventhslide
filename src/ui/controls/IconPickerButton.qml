pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// A row's icon choice in a form (a stack's, an output's): a button showing the
// current glyph and a caret, opening a grid of glyphs lined up with the
// button's right edge. ``icons`` are glyph ids.
AppButton {
    id: button
    property var icons: []
    property string current: ""
    signal picked(string id)

    hint: qsTr("Icon")
    splitMenu: true
    menuOpen: grid.visible
    iconSource: Icons.url(button.current, button.ink, 2)
    onClicked: grid.toggle()
    onMenuClicked: grid.toggle()

    AppMenu {
        id: grid
        anchorItem: button
        alignRight: true
        minWidth: 0
        columns: 6

        MenuHeading { text: qsTr("Icon") }
        Grid {
            leftPadding: 4
            rightPadding: 4
            bottomPadding: 4
            columns: grid.columns
            spacing: 3
            Repeater {
                model: button.icons
                delegate: AppButton {
                    id: choice
                    required property string modelData
                    size: "standard"
                    ghost: choice.modelData !== button.current
                    primary: choice.modelData === button.current
                    iconSource: Icons.url(choice.modelData, choice.ink, 2)
                    onClicked: {
                        grid.close()
                        button.picked(choice.modelData)
                    }
                }
            }
        }
    }
}
