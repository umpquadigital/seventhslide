import QtQuick
import QtQuick.Controls
import SeventhSlide

// A library tab's list of rows: the list's spacing, scroll bar and bounds,
// the marquee its selection draws, and what the tab says when the list is
// empty. It does not scroll while a marquee or a row is dragged, and its rows
// stay close up when some come in above (ListInsertGuard). The tab gives the
// model and the delegate, and names the selection as its ``marqueeSelection``
// so a press in its empty space draws one.
ListView {
    id: list

    required property LibraryTab libraryTab
    required property ListSelection selection
    /// What shows in place of rows when there are none; "" shows nothing.
    property string emptyText: ""
    /// What to do about it, under ``emptyText``; "" for nothing.
    property string emptyHint: ""

    clip: true
    spacing: Style.listGap
    boundsBehavior: Flickable.StopAtBounds
    interactive: !list.selection.marqueeActive && !list.libraryTab.libDragging
    ScrollBar.vertical: AppScrollBar {}

    ListInsertGuard {
        view: list
    }
    MarqueeRect {
        selection: list.selection
    }

    // On the list, not in what it scrolls, which an empty list leaves no
    // height: at the list's top, as the media tabs' note is.
    EmptyListNote {
        parent: list
        x: (list.width - width) / 2
        width: Math.max(0, list.width - 32)
        topPadding: 24
        visible: list.count === 0 && list.emptyText.length > 0
        z: 1
        title: list.emptyText
        hint: list.emptyHint
    }
}
