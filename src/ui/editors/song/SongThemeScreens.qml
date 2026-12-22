pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The picked theme change's text and background on each screen, as the
// right pane of the Lyrics page's well while a theme change is picked in the
// order. The slots edit the dialog's ThemeMapEditor, which hands the change's
// map back.
WellPane {
    id: screensPane
    /// The song being edited.
    required property SongEditState dialog
    readonly property bool picked: screensPane.dialog.selectedThemePlace >= 0

    ruleLeft: true
    title: qsTr("Themes")

    Flickable {
        id: screensFlick
        Layout.fillWidth: true
        Layout.fillHeight: true
        // The bar a gap in from the well's edge, as the Library's is; the
        // blocks stay 12 in from it without one.
        Layout.rightMargin: Style.scrollGap
        visible: screensPane.picked
        contentWidth: width - Style.scrollGutter(screensFlick)
        contentHeight: screens.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick
        ScrollBar.vertical: AppScrollBar {}

        Column {
            id: screens
            width: screensFlick.width - Style.scrollGutter(screensFlick)
            padding: 12
            rightPadding: 12 - Style.scrollGap
            spacing: 10

            EmptyListNote {
                visible: screenRepeater.count === 0
                width: screens.width - screens.leftPadding - screens.rightPadding
                topPadding: 24
                title: qsTr("No outputs yet")
                hint: qsTr("Add one in Settings › Outputs.")
            }

            // One block per screen: its icon and name, then its text and background
            // side by side (ThemeMapEditor.slotGroups).
            Repeater {
                id: screenRepeater
                model: screensPane.dialog.show ? screensPane.dialog.show.outputs : null
                delegate: ScreenThemeSlots {
                    id: screen
                    required property string name
                    required property string icon
                    width: screens.width - screens.leftPadding - screens.rightPadding
                    map: screensPane.dialog.themeMapEditor
                    outputName: screen.name
                    outputIcon: screen.icon
                }
            }
        }
    }

    Text {
        visible: !screensPane.picked
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.margins: 20
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.WordWrap
        text: qsTr("Pick a theme change to set its look on each screen.")
        color: Style.textCaption
        font.pixelSize: Style.fontBody
    }
}
