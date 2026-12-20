pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The grid of glyphs an icon choice opens (IconPickerButton's, a table's
// IconPickerCell's), under ``anchorItem`` with its right edge lined up with
// it. ``icons`` are glyph ids; the ``current`` one is lit. A pick closes it.
AppMenu {
    id: grid
    property var icons: []
    property string current: ""
    signal picked(string id)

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
            model: grid.icons
            delegate: AppButton {
                id: choice
                required property string modelData
                size: "standard"
                ghost: choice.modelData !== grid.current
                primary: choice.modelData === grid.current
                iconSource: Icons.url(choice.modelData, choice.ink, 2)
                onClicked: {
                    grid.close()
                    grid.picked(choice.modelData)
                }
            }
        }
    }
}
