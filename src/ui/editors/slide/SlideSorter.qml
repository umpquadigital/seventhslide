pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide
import "../../js/MultiSelect.js" as MultiSelect
import "../../js/Reorder.js" as Reorder

// The slide editor's sorter: the deck's slides (and cues, under line
// control) as thumbnails, picked, renamed and dragged into a new order. Shift
// picks a run of slides, and Ctrl+A every slide, for Copy. Its drag and row
// geometry are here, next to the list they measure. No header: the slide
// commands are on the ribbon's Slide tab.
Rectangle {
    id: sorterPane

    /// The editor's state.
    required property SlideEditState dialog
    readonly property bool lineControl: sorterPane.dialog.edit.cues.lineControl

    property int sorterDragSlide: -1
    property bool sorterDragging: false
    property int sorterDropInsertBefore: -1
    property int sorterDropLastCue: -1
    property int sorterHoverIndex: -1

    /// How tall a row of the sorter is, from its ``kind``. The rows'
    /// delegate takes its height from here.
    function sorterRowHeight(row) {
        if (!row || row.kind === "cue")
            return 28
        const w = Math.max(1, sorter.width - Style.scrollGutter(sorter))
        const scale = sorterPane.lineControl ? 0.55 : 1
        return Math.max(36, Math.round(w * sorterPane.dialog.canvasH / Math.max(1, sorterPane.dialog.canvasW) * scale))
    }

    /// The row (its delegate) made at ``contentY``, a point in the sorter's
    /// content, or the row whose gap below holds it; null when there is none.
    function sorterMadeRowAt(contentY) {
        let i = sorter.indexAt(1, contentY)
        if (i < 0)
            i = sorter.indexAt(1, contentY - sorter.spacing)
        return i >= 0 ? sorter.itemAtIndex(i) : null
    }

    /// The row at ``contentY``, a point in the sorter's content: the row
    /// there, or the one whose gap below holds it. Above the first row it is
    /// the first, below the last the last. A made row is its delegate; one
    /// the sorter has not made is read off the list, with its ``index``,
    /// ``y`` and ``height`` worked out from the rows above it. Null when
    /// there are no rows.
    function sorterRowAt(contentY) {
        if (sorter.count <= 0)
            return null
        const row = sorterPane.sorterMadeRowAt(contentY)
        if (row)
            return row
        const first = sorter.itemAtIndex(0)
        if (first && contentY < first.y)
            return first
        const last = sorter.itemAtIndex(sorter.count - 1)
        if (last && contentY >= last.y)
            return last
        const m = sorterPane.dialog.edit.slides.list
        let y = sorter.topMargin
        for (let i = 0; i < sorter.count; ++i) {
            const listed = m.rowAt(i)
            const h = sorterPane.sorterRowHeight(listed)
            if (contentY < y + h + sorter.spacing || i === sorter.count - 1) {
                return {
                    index: i,
                    kind: listed ? listed.kind : "",
                    slideIndex: listed ? listed.slideIndex : -1,
                    cueIndex: listed ? listed.cueIndex : -1,
                    y: y,
                    height: h
                }
            }
            y += h + sorter.spacing
        }
        return null
    }

    /// The cue whose row ends nearest ``contentY``; -1 when there are none.
    /// Read off the rows the sorter has made: the nearest cue ending above
    /// the point and the nearest ending below it. Only when the rows made
    /// run out before a cue does it go through every row.
    function sorterLastCueAt(contentY) {
        if (sorter.count <= 0)
            return -1
        const at = sorterPane.sorterRowAt(contentY)
        if (at) {
            let above = null
            let aboveKnown = false
            for (let i = at.index; i >= 0; --i) {
                const row = sorter.itemAtIndex(i)
                if (!row)
                    break
                if (row.kind === "cue" && row.y + row.height <= contentY) {
                    above = row
                    break
                }
                if (i === 0)
                    aboveKnown = true
            }
            let below = null
            let belowKnown = false
            for (let i = at.index; i < sorter.count; ++i) {
                const row = sorter.itemAtIndex(i)
                if (!row)
                    break
                if (row.kind === "cue" && row.y + row.height > contentY) {
                    below = row
                    break
                }
                if (i === sorter.count - 1)
                    belowKnown = true
            }
            if ((above || aboveKnown) && (below || belowKnown)) {
                if (!above && !below)
                    return -1
                if (!below)
                    return above.cueIndex
                if (!above)
                    return below.cueIndex
                const up = contentY - (above.y + above.height)
                const down = below.y + below.height - contentY
                return up <= down ? above.cueIndex : below.cueIndex
            }
        }
        const m = sorterPane.dialog.edit.slides.list
        let y = sorter.topMargin
        let best = -1
        let bestDist = Number.POSITIVE_INFINITY
        for (let i = 0; i < sorter.count; ++i) {
            const row = m.rowAt(i)
            y += sorterPane.sorterRowHeight(row)
            if (row && row.kind === "cue") {
                const dist = Math.abs(contentY - y)
                if (dist < bestDist) {
                    bestDist = dist
                    best = row.cueIndex
                }
            }
            y += sorter.spacing
        }
        return best
    }

    /// Where a drop at ``contentY`` lands: above or below the view, at the edge
    /// of what shows.
    function sorterInView(contentY) {
        return Math.max(sorter.contentY, Math.min(sorter.contentY + sorter.height, contentY))
    }

    Keys.onPressed: function (event) {
        if (event.matches(StandardKey.SelectAll)) {
            sorterPane.dialog.edit.slides.selectAll()
            event.accepted = true
        }
    }

    function sorterClearDrag() {
        sorterPane.sorterDragging = false
        sorterPane.sorterDropInsertBefore = -1
        sorterPane.sorterDropLastCue = -1
        sorterPane.sorterDragSlide = -1
    }

    function sorterRestoreScroll(y) {
        const restore = function () {
            if (!sorter)
                return
            const maxY = Math.max(0, sorter.contentHeight - sorter.height)
            sorter.contentY = Math.max(0, Math.min(maxY, y))
        }
        restore()
        Qt.callLater(restore)
    }

    /// Drop the dragged slide at ``contentY``: after the cue there in line
    /// control, else between two slides.
    function sorterDrop(contentY) {
        const from = sorterPane.sorterDragSlide
        const y = sorter.contentY
        const at = sorterPane.sorterInView(contentY)
        sorterPane.sorterClearDrag()
        const moved = sorterPane.lineControl
                      ? sorterPane.dialog.placeSlideThumb(from, sorterPane.sorterLastCueAt(at))
                      : sorterPane.dialog.reorderSlide(from, Reorder.slotInView(sorter, at))
        if (moved)
            sorterPane.sorterRestoreScroll(y)
    }

    Connections {
        target: sorterPane.dialog
        /// The cue's row is past the slides before it.
        function onCueShown(cueIndex) {
            for (let i = 0; i < sorter.count; ++i) {
                if (sorter.model.rowAt(i).cueIndex === cueIndex) {
                    sorter.positionViewAtIndex(i, ListView.Contain)
                    return
                }
            }
        }
    }

    // A well, as the stage and the sidebar are.
    color: Style.wellBg
    radius: Style.radiusLarge
    border.color: Style.wellEdge
    clip: true
        ListView {
            id: sorter
            x: Style.wellPad
            y: Style.wellPad
            width: Math.max(0, sorterPane.width - 2 * Style.wellPad)
            height: Math.max(0, sorterPane.height - 2 * Style.wellPad)
            clip: true
            spacing: sorterPane.lineControl ? 3 : 8
            highlightFollowsCurrentItem: false
            interactive: !sorterDrag.pressed && !sorterPane.sorterDragging
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { z: 30 }
            model: sorterPane.dialog.edit.slides.list
            delegate: Item {
                id: sortRow
                required property int index
                required property int slideIndex
                required property bool selected
                required property string kind
                required property int cueIndex
                required property string cueText
                /// The chords of a cue with no words, shown in their place.
                required property string cueChords
                required property bool cueSelected
                required property string cueIndicator
                required property string thumbUrl
                readonly property bool cueHover: !sorterPane.sorterDragging
                                                 && sorterPane.sorterHoverIndex === sortRow.index
                readonly property bool isBlank: !sortRow.cueText.length && !sortRow.cueChords.length
                width: sorter.width - Style.scrollGutter(sorter)
                height: sorterPane.sorterRowHeight(sortRow)
                opacity: (sorterPane.sorterDragging && sortRow.kind === "slide"
                          && sorterPane.sorterDragSlide === sortRow.slideIndex) ? 0.4 : 1

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 2
                    z: 30
                    visible: sorterPane.sorterDragging && !sorterPane.lineControl
                             && sorterPane.sorterDropInsertBefore === sortRow.slideIndex
                    color: Style.accent
                }
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 2
                    z: 30
                    visible: sorterPane.sorterDragging && sorterPane.lineControl
                             && sortRow.kind === "cue"
                             && sortRow.cueIndex === sorterPane.sorterDropLastCue
                    color: Style.accent
                }

                Rectangle {
                    visible: sortRow.kind === "cue"
                    anchors.fill: parent
                    radius: Style.radiusSmall
                    clip: true
                    color: {
                        if (sortRow.cueSelected)
                            return sortRow.cueHover ? Style.lineLiveHover : Style.lineLive
                        if (sortRow.selected)
                            return sortRow.cueHover ? Style.cueRowSelHover : Style.cueRowSel
                        return sortRow.cueHover ? Style.dialogRowHover : Style.dialogRow
                    }
                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 6
                        Rectangle {
                            id: cueIndBox
                            visible: sortRow.cueIndicator.length > 0
                            width: Math.max(22, indLbl.implicitWidth + 8)
                            height: 16
                            radius: 2
                            anchors.verticalCenter: parent.verticalCenter
                            color: sortRow.cueSelected ? Style.cueTagLive : Style.cueTag
                            BadgeText {
                                id: indLbl
                                anchors.centerIn: parent
                                text: sortRow.cueIndicator
                                color: sortRow.cueSelected ? Style.cueTagLiveInk : Style.cueTagInk
                                font.pixelSize: Style.fontMicro
                                font.bold: true
                            }
                        }
                        // The cue's words; its chords are on the slide, over them.
                        Text {
                            visible: sorterPane.dialog.cueInlineRenameIndex !== sortRow.cueIndex
                            width: parent.width - (cueIndBox.visible
                                   ? (cueIndBox.width + parent.spacing) : 0)
                            anchors.verticalCenter: parent.verticalCenter
                            text: sortRow.isBlank ? qsTr("(empty)") : sortRow.cueChords || sortRow.cueText
                            color: {
                                if (sortRow.cueSelected)
                                    return Style.textOnAccent
                                if (sortRow.selected)
                                    return sortRow.cueHover ? Style.lineInkLitHover : Style.lineInkLit
                                if (sortRow.isBlank)
                                    return sortRow.cueHover ? Style.textCaption : Style.textFaint
                                return sortRow.cueHover ? Style.lineInkLit : Style.text
                            }
                            font.pixelSize: Style.fontBody
                            elide: Text.ElideRight
                            font.italic: sortRow.isBlank
                        }
                        TextInput {
                            id: cueRenameInput
                            visible: sorterPane.dialog.cueInlineRenameIndex === sortRow.cueIndex
                            width: parent.width - (cueIndBox.visible
                                   ? (cueIndBox.width + parent.spacing) : 0)
                            height: parent.height
                            anchors.verticalCenter: parent.verticalCenter
                            color: Style.textOnAccent
                            font.pixelSize: Style.fontBody
                            verticalAlignment: TextInput.AlignVCenter
                            selectByMouse: true
                            clip: true
                            function startEditing() {
                                if (sortRow.cueIndex < 0
                                        || sorterPane.dialog.cueInlineRenameIndex !== sortRow.cueIndex)
                                    return
                                text = sorterPane.dialog.cueInlineRenameDraft
                                Qt.callLater(function () {
                                    if (sorterPane.dialog.cueInlineRenameIndex !== sortRow.cueIndex)
                                        return
                                    cueRenameInput.forceActiveFocus()
                                    cueRenameInput.selectAll()
                                })
                            }
                            onVisibleChanged: startEditing()
                            // A cue just inserted gets its row already being
                            // renamed: nothing changes for onVisibleChanged.
                            Component.onCompleted: startEditing()
                            onTextChanged: {
                                if (visible)
                                    sorterPane.dialog.cueInlineRenameDraft = text
                            }
                            onActiveFocusChanged: {
                                if (!activeFocus && sorterPane.dialog.cueInlineRenameIndex === sortRow.cueIndex)
                                    sorterPane.dialog.commitCueInlineRename()
                            }
                            Keys.onReturnPressed: sorterPane.dialog.commitCueInlineRename()
                            Keys.onEnterPressed: sorterPane.dialog.commitCueInlineRename()
                            Keys.onEscapePressed: sorterPane.dialog.cancelCueInlineRename()
                        }
                    }
                }
                Rectangle {
                    visible: sortRow.kind === "slide"
                    anchors.fill: parent
                    radius: Style.radiusSmall
                    color: Style.slideWell
                    border.width: sortRow.selected ? 2 : 1
                    border.color: sortRow.selected ? Style.accent : Style.edgeQuiet
                    clip: true
                    // The last picture stays while the next loads, so a
                    // slide drawn again never blinks empty.
                    Image {
                        anchors.fill: parent
                        anchors.margins: parent.border.width
                        asynchronous: true
                        retainWhileLoading: true
                        source: sortRow.kind === "slide" ? sortRow.thumbUrl : ""
                        fillMode: Image.PreserveAspectCrop
                        sourceSize: {
                            const maxEdge = 320
                            const cw = Math.max(1, sorterPane.dialog.canvasW)
                            const ch = Math.max(1, sorterPane.dialog.canvasH)
                            if (cw >= ch)
                                return Qt.size(maxEdge, Math.max(1, Math.round(maxEdge * ch / cw)))
                            return Qt.size(Math.max(1, Math.round(maxEdge * cw / ch)), maxEdge)
                        }
                    }
                    Text {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.margins: 4
                        text: String(sortRow.slideIndex + 1)
                        color: Style.textStrong
                        font.pixelSize: Style.fontCaption
                        font.bold: true
                        style: Text.Outline
                        styleColor: Style.outlineShade
                    }
                }
            }

            MouseArea {
                id: sorterDrag
                anchors.fill: parent
                anchors.rightMargin: Style.scrollGutter(sorter)
                z: 20
                hoverEnabled: true
                preventStealing: true
                propagateComposedEvents: true
                acceptedButtons: Qt.LeftButton
                property real pressY: 0
                property bool pressOnSlide: false
                cursorShape: {
                    if (sorterPane.sorterDragging || (pressed && pressOnSlide))
                        return Qt.ClosedHandCursor
                    const hovered = sorter.itemAtIndex(sorterPane.sorterHoverIndex)
                    if (!hovered)
                        return Qt.ArrowCursor
                    if (hovered.kind === "slide")
                        return Qt.OpenHandCursor
                    // A cue being renamed is a text field: the I-beam, as this
                    // area over the rows hides the field's own cursor.
                    return hovered.cueIndex === sorterPane.dialog.cueInlineRenameIndex
                           ? Qt.IBeamCursor : Qt.PointingHandCursor
                }
                /// The place in the sorter's content at ``y`` of the view.
                function contentYAt(y) {
                    return sorter.contentY + y
                }
                function updateHover(y) {
                    const row = sorterPane.sorterRowAt(contentYAt(y))
                    sorterPane.sorterHoverIndex = row ? row.index : -1
                }
                function updateDrop(y) {
                    MultiSelect.autoScrollView(sorter, y, 28, 16)
                    // What is under the pointer now, after the scroll.
                    const at = sorterPane.sorterInView(contentYAt(y))
                    if (sorterPane.lineControl)
                        sorterPane.sorterDropLastCue = sorterPane.sorterLastCueAt(at)
                    else
                        sorterPane.sorterDropInsertBefore = Reorder.slotInView(sorter, at)
                }
                onPressed: function (mouse) {
                    // Read off the row before anything here can remake it.
                    const row = sorterPane.sorterRowAt(contentYAt(mouse.y))
                    const kind = row ? row.kind : ""
                    const slideIndex = row ? row.slideIndex : -1
                    const cueIndex = row ? row.cueIndex : -1
                    if (sorterPane.dialog.cueInlineRenameIndex >= 0) {
                        if (kind === "cue" && cueIndex === sorterPane.dialog.cueInlineRenameIndex) {
                            mouse.accepted = false
                            return
                        }
                        sorterPane.dialog.commitCueInlineRename()
                    }
                    sorterPane.forceActiveFocus()
                    sorterPane.dialog.endTextEdit(true)
                    pressY = mouse.y
                    pressOnSlide = kind === "slide"
                    sorterPane.sorterClearDrag()
                    sorterPane.sorterDragSlide = pressOnSlide ? slideIndex : -1
                    if (kind === "cue") {
                        sorterPane.dialog.edit.cues.select(cueIndex)
                        sorterPane.dialog.ribbonTab = "cues"
                    }
                    mouse.accepted = pressOnSlide || kind === "cue"
                }
                onPositionChanged: function (mouse) {
                    if (!pressed) {
                        updateHover(mouse.y)
                        return
                    }
                    if (!pressOnSlide)
                        return
                    if (!sorterPane.sorterDragging && Math.abs(mouse.y - pressY) > Style.dragStart)
                        sorterPane.sorterDragging = true
                    if (sorterPane.sorterDragging)
                        updateDrop(mouse.y)
                }
                onReleased: function (mouse) {
                    if (sorterPane.sorterDragging) {
                        sorterPane.sorterDrop(contentYAt(mouse.y))
                    } else if (pressOnSlide) {
                        if (mouse.modifiers & Qt.ShiftModifier)
                            sorterPane.dialog.edit.slides.extendTo(sorterPane.sorterDragSlide)
                        else
                            sorterPane.dialog.edit.slides.select(sorterPane.sorterDragSlide)
                    }
                    sorterPane.sorterClearDrag()
                    pressOnSlide = false
                }
                onCanceled: {
                    sorterPane.sorterClearDrag()
                    pressOnSlide = false
                }
                onExited: {
                    if (!pressed)
                        sorterPane.sorterHoverIndex = -1
                }
                onDoubleClicked: function (mouse) {
                    const row = sorterPane.sorterRowAt(contentYAt(mouse.y))
                    const cueIndex = row && row.kind === "cue" ? row.cueIndex : -1
                    if (cueIndex >= 0) {
                        sorterPane.dialog.beginCueInlineRename(cueIndex)
                        mouse.accepted = true
                    }
                }
            }

            Rectangle {
                visible: sorterPane.sorterDragging
                width: sorter.width - Style.scrollGutter(sorter)
                height: 28
                y: Math.max(0, Math.min(sorter.height - 28, sorterDrag.mouseY - 14))
                z: 40
                radius: Style.radiusSmall
                color: Style.sorterDragBg
                border.color: Style.accent
                opacity: 0.92
                Text {
                    anchors.centerIn: parent
                    text: qsTr("Slide %1").arg(sorterPane.sorterDragSlide + 1)
                    color: Style.sorterDragInk
                    font.pixelSize: Style.fontBody
                    font.bold: true
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: Style.scrollGutter(sorter)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
                height: 2
                color: Style.accent
                z: 30
                visible: sorterPane.sorterDragging && !sorterPane.lineControl
                         && sorterPane.sorterDropInsertBefore >= sorterPane.dialog.edit.slides.count
            }
        }
}
