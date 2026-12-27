import QtQuick
import QtQuick.Controls
import SeventhSlide

// An area that scrolls down, its scrollbar beside what it holds: the content is
// as wide as the area less the bar's gutter, unless ``contentWidth`` says
// otherwise. The bar is made here, so a use sets none of its own.
Flickable {
    id: area

    /// Off for content that does not grow with its width (AppScrollBar).
    property alias stickyGutter: bar.stickyGutter

    contentWidth: width - Style.scrollGutter(area)
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    ScrollBar.vertical: AppScrollBar {
        id: bar
    }
}
