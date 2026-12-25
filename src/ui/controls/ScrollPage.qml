import QtQuick
import QtQuick.Controls
import SeventhSlide

// A window page that scrolls: what is declared inside, in one column. It fills
// what it stands in, a WindowShell's page area, and runs on into the room round
// it on the right (to the scroll gap short of the window's edge), above and
// below, so it scrolls under the whole page and its scrollbar sits at the
// window's edge, as far in as a well's from the well's; the column keeps to
// the page area, whether the bar shows or not.
// ``stickyGutter: false`` lets the scrollbar go once the page fits again.
// ``interactive: false`` holds the page still (while a row is being dragged).
Flickable {
    id: page
    default property alias content: column.data
    /// The column's width, for rows that size to it.
    readonly property alias columnWidth: column.width
    /// Whether the scrollbar's gutter stays once the page fits again, as it does
    /// for 16:9 lists (AppScrollBar). Off for a page whose window grows and
    /// shrinks with it.
    property alias stickyGutter: bar.stickyGutter

    readonly property int bleedRight: Style.windowPagePadX - Style.scrollGap
    readonly property int bleedTop: Style.windowPagePadTop
    readonly property int bleedBottom: Style.windowPagePadBottom

    anchors.fill: parent
    anchors.rightMargin: -page.bleedRight
    anchors.topMargin: -page.bleedTop
    anchors.bottomMargin: -page.bleedBottom

    contentWidth: width - Math.max(page.bleedRight, Style.scrollGutter(page))
    contentHeight: column.implicitHeight
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    ScrollBar.vertical: AppScrollBar {
        id: bar
    }

    Column {
        id: column
        width: page.contentWidth
        topPadding: page.bleedTop
        bottomPadding: page.bleedBottom
    }
}
