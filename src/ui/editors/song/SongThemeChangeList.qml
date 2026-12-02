pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The song's theme changes, in play order, as the left pane of the Lyrics
// page's well while a theme change is picked in the order: a card each, as
// the theme picker's are, with a picture of a slide as the first screen plays
// it (ThemeController.songChangeLooks), the order's Th chip on it, over its
// name (Theme Change 1). The cards are never narrower than the longest name,
// so however many there are, each is read whole. Pick one to set its themes
// in the pane beside it (SongThemeScreens); the picked one is kept in view.
// The order's chips and + add and remove them.
WellPane {
    id: listPane
    /// The song being edited.
    required property SongEditState dialog
    /// The picked change's place in ``dialog.themeChipList``, or -1.
    readonly property int selectedIndex: {
        const list = listPane.dialog.themeChipList
        for (let i = 0; i < list.length; ++i) {
            if (Number(list[i].orderIndex) === listPane.dialog.selectedThemePlace)
                return i
        }
        return -1
    }
    /// The screen the pictures show: the first.
    readonly property var outputs: listPane.dialog.session ? listPane.dialog.session.outputs : null
    readonly property string outputName: listPane.outputs && listPane.outputs.names.length
                                         ? String(listPane.outputs.names[0]) : ""

    /// Each change's look on that screen, in play order, as the song is
    /// edited: ``[{themeId, bgId, url}]``, one per ``dialog.themeChipList``.
    /// The theme priority and the service's picks cannot change while the
    /// editor is open, so the chips, the order and the themes are all it
    /// follows.
    readonly property var looks: {
        const themes = listPane.dialog.session ? listPane.dialog.session.themes : null
        // libraryRevision is read so an edited, renamed or deleted theme repaints.
        if (!themes || themes.libraryRevision < 0 || !listPane.outputName.length)
            return []
        return themes.songChangeLooks(listPane.outputName, listPane.dialog.chipMapsAsEdited(),
                                      listPane.dialog.orderChips)
    }

    title: qsTr("Changes")

    /// The name of the ``n``th change in the order.
    function changeName(n) {
        return qsTr("Theme Change %1").arg(n)
    }

    // The longest name, the last's: the cards are made wide enough for it.
    TextMetrics {
        id: longestName
        font.pixelSize: Style.fontBody
        font.weight: Font.DemiBold
        font.features: { "tnum": 1 }
        text: listPane.changeName(Math.max(1, listPane.dialog.themeChipList.length))
    }

    onSelectedIndexChanged: listPane.showPicked()
    onVisibleChanged: listPane.showPicked()

    /// Scroll the picked change into view: one picked in a long order may
    /// be any number of rows down.
    function showPicked() {
        if (listPane.visible && listPane.selectedIndex >= 0)
            Qt.callLater(function () {
                if (listPane.selectedIndex >= 0 && listPane.selectedIndex < cards.count)
                    cards.positionViewAtIndex(listPane.selectedIndex, GridView.Contain)
            })
    }

    GridView {
        id: cards
        objectName: "themeChangeCards"
        /// The gap between cards, and around them.
        readonly property int gap: 8
        /// The name's inset from the card's sides.
        readonly property int namePad: 10
        /// As many columns as fit cards at least this wide: never too narrow
        /// for the longest name.
        readonly property int minCardW: Math.max(120, Math.ceil(longestName.advanceWidth)
                                                      + 2 * cards.namePad + 2)
        /// Each column is a card and the gap after it, so a card is
        /// ``cellWidth - gap``, never less than ``minCardW``.
        readonly property int columns: Math.max(1, Math.floor((cards.width - cards.leftMargin
                                                               - cards.rightMargin)
                                                              / (cards.minCardW + cards.gap)))
        readonly property int footerH: 30

        Layout.fillWidth: true
        Layout.fillHeight: true
        topMargin: cards.gap
        bottomMargin: cards.gap
        leftMargin: cards.gap
        // The cards end a gap in from the edge, the scrollbar in its gutter.
        rightMargin: Style.scrollGutter(cards)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        cellWidth: Math.floor((cards.width - cards.leftMargin - cards.rightMargin) / cards.columns)
        cellHeight: Math.round((cards.cellWidth - cards.gap) * 9 / 16) + cards.footerH + cards.gap
        model: listPane.dialog.themeChipList
        ScrollBar.vertical: AppScrollBar {}
        // The list is made anew whenever the order changes, which puts the
        // view back at the top: the picked card is brought back into view.
        onModelChanged: listPane.showPicked()

        delegate: Item {
            id: cell
            required property int index
            required property var modelData
            readonly property string chipCode: String(cell.modelData.code)
            readonly property int place: Number(cell.modelData.orderIndex)
            readonly property bool picked: cell.index === listPane.selectedIndex

            width: cards.cellWidth
            height: cards.cellHeight

            Rectangle {
                id: card
                width: parent.width - cards.gap
                height: parent.height - cards.gap
                radius: Style.radiusLarge
                color: Style.groupBg
                clip: true

                HoverHandler {
                    id: hover
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        listPane.dialog.flushSelectedChipMap()
                        listPane.dialog.selectedOrderIndex = cell.place
                        listPane.dialog.syncThemeMapFromChip(cell.chipCode, cell.place)
                    }
                }

                // A slide in the change's look.
                Rectangle {
                    id: preview
                    width: parent.width
                    height: parent.height - cards.footerH
                    color: Style.thumbWellDark
                    topLeftRadius: Style.radiusLarge
                    topRightRadius: Style.radiusLarge
                    RoundedImage {
                        anchors.fill: parent
                        topLeftRadius: Style.radiusLarge
                        topRightRadius: Style.radiusLarge
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        cache: true
                        sourceSize: Qt.size(Math.max(160, preview.width * 2),
                                            Math.max(90, preview.height * 2))
                        source: cell.index < listPane.looks.length
                                ? String(listPane.looks[cell.index].url) : ""
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Style.groupEdge
                    }
                    // The order's chip for it, edged as the order edges the
                    // picked one.
                    Rectangle {
                        x: 6
                        y: 6
                        height: 18
                        width: chipLabel.implicitWidth + 10
                        radius: Style.radiusSmall
                        color: Style.chipThemeBg
                        border.color: cell.picked ? Style.focusEdge : Style.chipThemeEdge
                        BadgeText {
                            id: chipLabel
                            anchors.centerIn: parent
                            text: listPane.dialog.chipLabel(cell.chipCode)
                            color: Style.chipThemeInk
                            font.pixelSize: Style.fontSmall
                            font.bold: true
                        }
                    }
                }

                // Its name, whole: the card is as wide as the longest.
                Text {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: preview.bottom
                    anchors.bottom: parent.bottom
                    leftPadding: cards.namePad
                    rightPadding: cards.namePad
                    verticalAlignment: Text.AlignVCenter
                    text: listPane.changeName(cell.index + 1)
                    color: cell.picked ? Style.textStrong : Style.textBright
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    font.features: { "tnum": 1 }
                    elide: Text.ElideRight
                }

                Rectangle {
                    anchors.fill: parent
                    radius: card.radius
                    color: "transparent"
                    border.width: cell.picked ? 2 : 1
                    border.color: cell.picked ? Style.edgeSelected
                                              : (hover.hovered ? Style.edgeHoverAccent : Style.groupEdge)
                }
            }
        }
    }
}
