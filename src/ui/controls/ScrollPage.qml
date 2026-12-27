import QtQuick
import SeventhSlide

// A window page that scrolls: what is declared inside, in one column. It fills
// a WindowShell's page area, and runs on into the room round it on the right,
// above and below, so its scrollbar sits at the window's edge; the column keeps
// to the page area.
ScrollArea {
    id: page
    default property alias content: column.data
    /// The column's width, for rows that size to it.
    readonly property alias columnWidth: column.width

    readonly property int bleedRight: Style.windowPagePadX - Style.scrollGap
    readonly property int bleedTop: Style.windowPagePadTop
    readonly property int bleedBottom: Style.windowPagePadBottom

    anchors.fill: parent
    anchors.rightMargin: -page.bleedRight
    anchors.topMargin: -page.bleedTop
    anchors.bottomMargin: -page.bleedBottom

    contentWidth: width - Math.max(page.bleedRight, Style.scrollGutter(page))
    contentHeight: column.implicitHeight

    Column {
        id: column
        width: page.contentWidth
        topPadding: page.bleedTop
        bottomPadding: page.bleedBottom
    }
}
