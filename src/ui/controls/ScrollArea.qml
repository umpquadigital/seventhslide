import QtQuick
import QtQuick.Controls
import SeventhSlide

// An area that scrolls down, its scrollbar beside what it holds: the content is
// as wide as the area less the bar's gutter, unless ``contentWidth`` says
// otherwise. The bar is made here, so a use sets none of its own.
Flickable {
    id: area

    /// Whether the scrollbar's gutter stays once the content fits again, as it
    /// does for 16:9 lists (AppScrollBar). Off for a page whose window grows and
    /// shrinks with it, or content that does not grow with its width.
    property alias stickyGutter: bar.stickyGutter

    contentWidth: width - Style.scrollGutter(area)
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    ScrollBar.vertical: AppScrollBar {
        id: bar
    }
}
