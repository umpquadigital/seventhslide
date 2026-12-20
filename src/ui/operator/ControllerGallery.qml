pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// A well's slides or images as thumbnails in the primary output's shape, each
// over its number: the live one edged blue, the next green. As many stand
// side by side as the Controller's size slider asks (ControllerGallerySize),
// or as fit at ~220px. The live one is kept in view as it moves.
GridView {
    id: galleryView
    /// Untyped, since ControllerWell makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var well // ControllerWell

    // Cells carry half the gap on each side, so the view sits half a gap
    // outside the well padding and the thumbs still line up with it.
    readonly property int gap: 6
    // Same upper-third anchor as the line list.
    readonly property real followAnchor: 0.37
    // Width the thumbs span, without the two outer half-gaps.
    readonly property int layoutW: width - gap
    /// How many stand side by side: those asked for, or as many as fit.
    readonly property int columnCount:
        Math.min(galleryView.well.session.controllerLayout.galleryColumns, galleryView.mostColumns)
        || galleryView.fittingColumns
    /// The most this one shows: up to 8, while each is at least
    /// shortestThumb tall, and never fewer than fit. A count asked for in a
    /// wider window is kept, and shown as this many.
    readonly property int mostColumns:
        Math.max(fittingColumns,
                 Math.min(8, Math.floor((layoutW + gap) / (shortestThumb * slideAspect + gap))))
    /// Three number strips: shorter, a thumb is mostly its number.
    readonly property int shortestThumb: 54
    /// As many as fit at their usual size.
    readonly property int fittingColumns: {
        const minCell = Math.min(220, Math.max(1, layoutW))
        return Math.max(1, Math.floor((layoutW + gap) / (minCell + gap)))
    }
    // The slides' shape: the primary output's, no taller than 9:16.
    readonly property real slideAspect:
        galleryView.well.ready ? Math.max(9 / 16, galleryView.well.show.outputPreviews.slideAspect) : 16 / 9
    // From the gutter-free width, so the scrollbar appearing cannot
    // shrink rows and toggle overflow.
    readonly property int thumbH:
        Math.max(1, Math.round((layoutW - gap * (columnCount - 1)) / columnCount
                               / galleryView.slideAspect))
    // The scrollbar gutter narrows the thumbs inside their cells rather
    // than the cells: cellWidth feeding contentHeight would loop.
    readonly property real thumbW:
        Math.max(1, (width - Style.scrollGutter(galleryView) - gap * columnCount) / columnCount)
    /// The size its pictures are asked for at: in steps, so thumbs growing
    /// with the well are not drawn again at every pixel. The least that
    /// covers a thumb on the screen, twice over for a small one.
    readonly property size pictureSize: {
        const shown = Math.max(thumbW, thumbH) * Screen.devicePixelRatio
        const wanted = Math.max(shown, Math.min(512, 2 * shown))
        // The image thumb tiers (media_thumb_cache.hpp).
        const edge = [160, 320, 512, 1024].find(step => step >= wanted) ?? 1920
        // An image is fitted in what is asked for, then cropped to the thumb:
        // a square leaves a tall one more of its width.
        if (galleryView.well.ready && galleryView.well.view.imageMode)
            return Qt.size(edge, edge)
        return slideAspect >= 1 ? Qt.size(edge, Math.round(edge / slideAspect))
                                : Qt.size(Math.round(edge * slideAspect), edge)
    }

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    // Floored to 1/16 px so GridView always lays out columnCount columns.
    cellWidth: Math.max(1, Math.floor(width / columnCount * 16) / 16)
    cellHeight: thumbH + gap
    model: visible && galleryView.well.ready ? galleryView.well.view.lines : null
    ScrollBar.vertical: AppScrollBar {}

    NumberAnimation {
        id: galleryFollowAnim
        target: galleryView
        property: "contentY"
        duration: 220
        easing.type: Easing.OutCubic
    }

    // Where it stands is counted from its first row's top, which is at
    // originY: laying out cells of a new size moves it off 0.

    /// The furthest it scrolls, from its rows rather than
    /// contentHeight, which a reset leaves stale until the view lays
    /// out again.
    function maxContentY() {
        return Math.max(0, Math.ceil(count / columnCount) * cellHeight - height)
    }

    /// Where it stands, or where the follow under way will stop.
    function restingContentY() {
        return (galleryFollowAnim.running ? galleryFollowAnim.to : contentY) - originY
    }

    /// Put it at ``y`` at once.
    function placeAt(y) {
        galleryFollowAnim.stop()
        contentY = originY + Math.max(0, Math.min(y, maxContentY()))
    }

    function followActiveThumb(animated) {
        if (!galleryView.well.autoScroll || !visible || !galleryView.well.ready)
            return
        const idx = galleryView.well.view.lineCursor
        if (idx < 0 || height <= 0 || count <= 0)
            return
        const top = Math.floor(idx / columnCount) * cellHeight + gap / 2
        // One taller than the view shows from its top.
        const ideal = top - Math.max(gap / 2, (height - thumbH) * followAnchor)
        const target = originY + Math.max(0, Math.min(ideal, maxContentY()))
        galleryFollowAnim.stop()
        if (!animated || Math.abs(contentY - target) < 0.5) {
            contentY = target
            return
        }
        galleryFollowAnim.from = contentY
        galleryFollowAnim.to = target
        galleryFollowAnim.start()
    }

    /// A thumb in the top row, as it last stood still in size: read as it
    /// scrolls, not while its cells change size, when where they stand is
    /// half the old rows and half the new.
    property int _topThumb: 0
    property bool _resizing: false

    /// Its thumbs changed size: the live one is brought back in view, or with
    /// none to follow, the thumb at the top before stays in the top row. The
    /// same thumb through every size until it is scrolled: a row's first one
    /// would drift back a step at each.
    function resized() {
        if (_resizing)
            return
        _resizing = true
        Qt.callLater(galleryView.settleRows)
    }
    function settleRows() {
        const top = _topThumb
        forceLayout()
        _resizing = false
        if (galleryView.well.autoScroll && galleryView.well.ready && galleryView.well.view.lineCursor >= 0) {
            followActiveThumb(false)
            return
        }
        placeAt(Math.floor(top / columnCount) * cellHeight)
        _topThumb = top
    }

    onMovementStarted: galleryFollowAnim.stop()
    // Its thumbs listed anew, in place at once: a reset says
    // countChanged, a model newly given (the view shown) says
    // modelChanged. Both place, so the order between them is moot.
    onModelChanged: if (visible && count > 0)
                        galleryView.well.placeList()
    onCountChanged: if (visible && count > 0)
                        galleryView.well.placeList()
    onCellHeightChanged: galleryView.resized()
    onColumnCountChanged: galleryView.resized()
    onContentYChanged: if (!galleryView._resizing)
                           galleryView._topThumb = Math.floor((contentY - originY + gap) / cellHeight)
                                                   * columnCount

    delegate: Item {
        id: cell
        required property int index
        required property int lineIndex
        required property string text
        required property string label
        required property bool isCurrent
        required property bool isNext
        /// The slide's build steps, and which is live.
        required property int steps
        required property int currentStep
        /// Marked next: only in the well the keys drive.
        readonly property bool marksNext: cell.isNext && galleryView.well.keyed
        /// Outlined, as live or next.
        readonly property bool marked: cell.isCurrent || cell.marksNext

        width: galleryView.cellWidth
        height: galleryView.cellHeight

        Rectangle {
            id: thumb
            objectName: "wellThumb"
            // Pull each column left by what the gutter took from the cells before it.
            x: galleryView.gap / 2 + (cell.index % galleryView.columnCount)
               * (galleryView.thumbW + galleryView.gap - galleryView.cellWidth)
            y: galleryView.gap / 2
            width: galleryView.thumbW
            height: galleryView.thumbH
            radius: Style.radiusSmall
            color: Style.subheaderBg
            clip: true

            Image {
                anchors.fill: parent
                source: {
                    if (!galleryView.well.ready)
                        return ""
                    const files = galleryView.well.session.media.filesRevision
                    if (galleryView.well.view.imageMode)
                        return galleryView.well.session.media.mediaThumbUrl(MediaKind.Image, cell.text, files)
                    return galleryView.well.show.outputPreviews.slideThumbUrl(
                        galleryView.well.view, cell.lineIndex, files)
                }
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: true
                sourceSize: galleryView.pictureSize
                retainWhileLoading: true
            }

            // Index strip (web `.img-thumb-num`). Over the
            // thumb's click area, so its step marks take theirs.
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 18
                z: 3
                color: Style.thumbLabelBg

                BadgeText {
                    anchors.centerIn: parent
                    text: cell.label.length ? cell.label : String(cell.lineIndex + 1)
                    color: Style.textBright
                    font.pixelSize: Style.fontSmall
                    font.weight: Font.Medium
                }
                // The slide's steps: one mark each, those played
                // filled on the live slide; a mark goes to its step.
                Row {
                    objectName: "slideSteps"
                    visible: cell.steps > 1
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 3
                    z: 3
                    Repeater {
                        model: cell.steps > 1 ? cell.steps : 0
                        delegate: Rectangle {
                            id: mark
                            required property int index
                            width: 7
                            height: 7
                            radius: 3.5
                            color: cell.isCurrent && mark.index <= cell.currentStep
                                   ? Style.textBright : "transparent"
                            border.color: Style.textBright
                            border.width: 1
                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -3
                                cursorShape: Qt.PointingHandCursor
                                onPressed: galleryView.well.interacted()
                                onClicked: galleryView.well.view.jumpToStep(cell.lineIndex, mark.index)
                            }
                        }
                    }
                }
            }

            // Its corners rounded as the thumb is: its clip cuts the picture
            // square, so a frame in the well's colour, its inner edge the
            // thumb's curve, covers the picture's corners past it. Clipped to
            // the thumb, only those corners of it show.
            Rectangle {
                anchors.fill: parent
                anchors.margins: -Style.radiusSmall
                radius: 2 * Style.radiusSmall
                color: "transparent"
                border.width: Style.radiusSmall
                border.color: Style.wellBg
                z: 3.5
            }

            // Its edge, over the picture: live (blue), next (green) or
            // under the pointer.
            Rectangle {
                objectName: "thumbEdge"
                anchors.fill: parent
                radius: parent.radius
                color: "transparent"
                border.width: cell.marked ? 3 : 2
                border.color: {
                    if (cell.isCurrent)
                        return Style.liveThumbEdge
                    if (cell.marksNext)
                        return Style.thumbNext
                    return thumbHover.containsMouse ? Style.edgeStrong : "transparent"
                }
                z: 4
            }

            MouseArea {
                id: thumbHover
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onPressed: galleryView.well.interacted()
                onClicked: galleryView.well.jumpToLineFromList(cell.lineIndex)
            }
        }
    }
}
