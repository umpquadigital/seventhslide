pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide
import "../js/ListKeys.js" as ListKeys
import "../js/MultiSelect.js" as MultiSelect

// The open service's items: one row each, selected, reordered by drag, and
// taking drops from the library. The row live on the focused stack is blue;
// one cued in its Preview is not marked here (the Preview's well shows it).
// A double-click sends a row to its stack (cued, where the stack has a
// Preview); Shift+double-click sends it straight live. A row dragged onto one
// of the Controller's stack tabs is sent there instead, once (the panel's
// trackRowStackDrop and finishItemDrag), with Shift held at the drop: live. A
// schedule's entry says beneath its title how long it plays and when, or what
// keeps it from playing. A press gives the list the keys (ListKeys): Return
// is a double-click on the current row, F2 edits it. Delete is not a key
// here: an entry taken out of the rundown cannot be put back.
ListView {
        id: itemList
    /// Divider id -> true, for the sections collapsed.
    property var collapsedSections: ({})
    function isCollapsed(dividerId) {
        return dividerId >= 0 && !!itemList.collapsedSections[String(dividerId)]
    }
    function toggleSection(dividerId) {
        const key = String(dividerId)
        const next = Object.assign({}, itemList.collapsedSections)
        if (next[key])
            delete next[key]
        else
            next[key] = true
        itemList.collapsedSections = next
        // What folds away is no longer selected: what is not seen is not
        // deleted.
        const picked = itemList.panel.itemSelection
        picked.rowsChanged()
        picked.set(picked.keys.filter(k => picked.rowOfKey(k) >= 0))
    }
    /// Row ``row`` is folded away in a collapsed section.
    function folded(row) {
        const at = itemList.model.index(row, 0)
        return itemList.model.data(at, ServiceItemModel.ItemTypeRole) !== "divider"
            && itemList.isCollapsed(itemList.model.data(at, ServiceItemModel.SectionIdRole))
    }
    /// Untyped, since ServicePanel makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
    required property var panel // ServicePanel
    /// What follows the pointer while a row is dragged.
    required property Item ghost
        anchors.fill: parent
        anchors.margins: Style.wellPad
        clip: true
        model: itemList.panel.show ? itemList.panel.show.rundown.items : null
        spacing: Style.listGap
        boundsBehavior: Flickable.StopAtBounds
        interactive: !itemList.panel.itemSelection.marqueeActive && !itemList.dragActive
        // The current row is only the one a press holds: a view keeps its
        // current item made, so a drag that scrolls it far out of view
        // still has its mouse.
        keyNavigationEnabled: false
        highlightFollowsCurrentItem: false
        currentIndex: -1
        // A model given once the view is made makes its first row current.
        onModelChanged: currentIndex = -1
        ScrollBar.vertical: AppScrollBar {}

        // On the list, not in what it scrolls, as the Library's is.
        EmptyListNote {
            parent: itemList
            x: 10
            width: Math.max(0, itemList.width - 20)
            topPadding: 24
            visible: itemList.count === 0
            title: itemList.panel.serviceOpen ? qsTr("Nothing here yet") : qsTr("No service open")
            hint: itemList.panel.serviceOpen ? qsTr("Drag items in from the library.")
                                             : qsTr("Pick one above.")
        }
        // A folded panel's list keeps the keys it had but answers none.
        Keys.onPressed: function (event) {
            if (!itemList.visible || !itemList.panel.show)
                return
            const picked = itemList.panel.itemSelection
            if (ListKeys.isActivate(event)) {
                const row = picked.rowOfKey(picked.current)
                if (row >= 0)
                    itemList.panel.show.live.selectServiceItem(row, !!(event.modifiers & Qt.ShiftModifier))
                event.accepted = true
            } else if (ListKeys.isEdit(event)) {
                itemList.panel.toolEditItem()
                event.accepted = true
            }
        }
        ListInsertGuard {
            view: itemList
        }

        // Empty-list / container cue while dragging from the library.
        Rectangle {
            anchors.fill: parent
            z: -1
            radius: Style.radiusSmall
            color: "transparent"
            border.width: itemList.panel.libAddDragActive
                          && itemList.reorder.insertBefore >= 0 ? 1 : 0
            border.color: Style.accent
            opacity: 0.7
        }

        /// The row held and the slot it would drop into, and what its ghost
        /// shows: the reorder's label, icon kind and number. A drop from the
        /// library draws its insert line at the same ``insertBefore``.
        readonly property ReorderDrag reorder: ReorderDrag {
            view: itemList
            count: itemList.count
            onGhostMoved: function (item, x, y) {
                itemList.reorder.placeGhost(itemList.ghost, item, x, y)
            }
        }
        /// A row is being dragged.
        readonly property bool dragActive: itemList.reorder.active
        // The rest of the ghost's face, and how many rows go with it.
        property bool dragIsDivider: false
        property bool dragIsLive: false
        property int dragMoveCount: 1

        /// Pick up ``rowItem`` (and the rows selected with it), grabbed at
        /// (grabX, grabY) in it.
        function startRowDrag(rowItem, grabX, grabY) {
            const n = (itemList.panel.selectedItemIds.length > 1
                       && itemList.panel.itemSelection.contains(rowItem.itemId))
                    ? itemList.panel.selectedItemIds.length : 1
            itemList.dragMoveCount = n
            itemList.dragIsDivider = n > 1 ? false : rowItem.isDivider
            itemList.dragIsLive = rowItem.selected
            itemList.reorder.start(n > 1 ? qsTr("%n item(s)", "", n) : rowItem.title,
                                   n > 1 ? "" : rowItem.iconKind,
                                   n > 1 ? 0 : rowItem.displayNumber, grabX, grabY)
        }

        /// The row drag is over: nothing held, no slot, no ghost.
        function endRowDrag() {
            itemList.reorder.cancel()
            itemList.dragMoveCount = 1
        }

        delegate: Rectangle {
            id: row
            required property string title
            required property string itemType
            required property int itemIndex
            required property var itemId
            required property bool selected
            required property int displayNumber
            required property var folderImages
            required property string mediaFile
            required property int mediaKind
            required property string stackId
            required property string stackIcon
            required property var alsoPlayIds
            required property string alsoPlayWith
            required property int linkSet
            required property var sectionId
            /// Its section is collapsed: the row is hidden.
            readonly property bool folded: !row.isDivider && itemList.isCollapsed(row.sectionId)
            /// A divider whose section is collapsed.
            readonly property bool sectionShut: row.isDivider && itemList.isCollapsed(row.itemId)
            /// A divider whose section can be played: not in a program's
            /// show, whose stacks go by its schedule.
            readonly property bool sectionPlayable: row.isDivider && !!itemList.panel.show
                                                    && !itemList.panel.show.stacks.loopsKept
            /// A divider whose section plays (show.sections).
            readonly property bool sectionPlaying: row.sectionPlayable
                    && itemList.panel.show.sections.playingIds.indexOf(row.itemId) >= 0
            visible: !row.folded

            width: ListView.view.width - Style.scrollGutter(ListView.view)
            readonly property bool isDivider: row.itemType === "divider"
            readonly property bool isImageFolder: row.itemType === "image_folder"
            readonly property var images: {
                if (!row.isImageFolder || !row.folderImages)
                    return []
                return row.folderImages
            }
            readonly property bool folderOpen: row.isImageFolder
                    && itemList.panel.isFolderExpanded(row.itemId)
            readonly property bool isDragging: itemList.dragActive
                    && (itemList.reorder.from === row.itemIndex
                        || (itemList.dragMoveCount > 1
                            && itemList.panel.itemSelection.contains(row.itemId)))
            readonly property bool uiSelected: itemList.panel.itemSelection.contains(row.itemId)
            readonly property bool isLinked: !!(row.alsoPlayIds && row.alsoPlayIds.length)
                    || !!(row.alsoPlayWith && row.alsoPlayWith.length)
            readonly property bool hasStackPin: !!(row.stackId && row.stackId.length)
            /// Where the lines end: short of the stack pin, when there is
            /// one, or a divider's play button.
            readonly property int endInset: row.isDivider ? Style.sectionPlayInset + 14
                                          : row.hasStackPin ? 10 + 14 + 6 : 10
            readonly property string iconKind: itemList.panel.typeIconKind(row.itemType)
            /// What the schedule says of the row, when it is an entry's.
            readonly property var entry: itemList.panel.scheduleEntries[String(row.itemId)] || null
            readonly property string entryNote: {
                if (!row.entry)
                    return ""
                if (row.entry.problem.length)
                    return row.entry.problem
                if (row.entry.neverReached)
                    return qsTr("Never reached: another entry holds its stack for good by then.")
                if (row.entry.stackGone)
                    return qsTr("Its stack is gone: it plays on its content’s stack.")
                return ""
            }
            readonly property int lineH: row.isDivider ? Style.dividerRowH : Style.listRowH
            /// The pointer is on the row, or on its play button.
            readonly property bool hovered: rowDrag.containsMouse || sectionPlay.hovered
            /// Room above a divider, between its section and the one before;
            /// none above the first row.
            readonly property int gapAbove: row.isDivider && row.itemIndex > 0 ? Style.sectionGap : 0
            readonly property int headerH: row.lineH + (row.entry ? 14 : 0)
            readonly property int nestedH: row.folderOpen
                    ? Math.max(0, row.images.length) * 28 : 0
            // A hidden row takes back the gap the view puts after it.
            height: row.folded ? -itemList.spacing : row.gapAbove + row.headerH + row.nestedH
            radius: Style.radiusSmall
            opacity: row.isDragging ? 0.4 : 1
            // A divider's band is its own (dividerBand).
            color: {
                if (row.isDivider)
                    return "transparent"
                if (row.selected)
                    return rowDrag.containsMouse ? Style.liveRowHover : Style.liveRow
                return Style.panelRowBg(row.uiSelected, rowDrag.containsMouse)
            }
            clip: true

            // Drop insert indicators.
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 2
                z: 3
                visible: (itemList.dragActive || itemList.panel.libAddDragActive)
                         && itemList.reorder.insertBefore === row.itemIndex
                color: Style.accent
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                z: 3
                visible: (itemList.dragActive || itemList.panel.libAddDragActive)
                         && itemList.reorder.insertBefore === row.itemIndex + 1
                         && row.itemIndex === itemList.count - 1
                color: Style.accent
            }

            Rectangle {
                id: dividerBand
                visible: row.isDivider
                anchors.fill: headerRow
                // Rounded above, square below: it heads the rows under it.
                radius: Style.radiusSmall
                bottomLeftRadius: 0
                bottomRightRadius: 0
                color: Style.dividerBand(row.hovered || row.uiSelected)
                // Raised: lit along its top.
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: Style.radiusSmall
                    anchors.rightMargin: Style.radiusSmall
                    height: 1
                    color: Style.dividerEdge(row.hovered || row.uiSelected)
                }
            }

            Item {
                id: headerRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.topMargin: row.gapAbove
                height: row.headerH

                RowLayout {
                    // Over the row's press, for its play button; the rest
                    // of it takes no mouse.
                    z: 1
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: row.lineH
                    anchors.leftMargin: 10
                    anchors.rightMargin: row.endInset
                    spacing: 6
                    opacity: row.entry && row.entry.neverReached ? 0.55 : 1

                    // Collapses its section, or opens it.
                    Image {
                        visible: row.isDivider
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        Layout.rightMargin: 2
                        source: Icons.url(row.sectionShut ? "chevronRight" : "chevronDown", Style.textCaption, 2.5)
                        sourceSize: Qt.size(10, 10)
                    }
                    Image {
                        visible: row.isImageFolder
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        Layout.rightMargin: 2
                        source: Icons.url(row.folderOpen ? "chevronDown" : "chevronRight",
                                          row.selected || row.uiSelected ? Style.textStrong : Style.textCaption, 2.5)
                        sourceSize: Qt.size(10, 10)
                    }

                    Text {
                        visible: !row.isDivider && row.displayNumber > 0
                        text: row.displayNumber + "."
                        color: row.selected || row.uiSelected ? Style.textStrong : Style.textMuted
                        font.pixelSize: Style.fontBody
                        Layout.preferredWidth: implicitWidth
                    }

                    Image {
                        visible: !row.isDivider && row.iconKind.length > 0
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        source: itemList.panel.iconUrl(row.iconKind,
                                             row.selected || row.uiSelected ? Style.textStrong : Style.iconIdle)
                        sourceSize: Qt.size(14, 14)
                        smooth: true
                        asynchronous: false
                        cache: true
                    }

                    // A quiet label over its rows, below the panel's title
                    // and toolbar: small, grey, a little heavy.
                    Text {
                        visible: row.isDivider
                        Layout.fillWidth: true
                        text: row.title
                        color: Style.textMuted
                        font.pixelSize: Style.fontSmall
                        font.weight: Font.DemiBold
                        font.letterSpacing: 0.3
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: !row.isDivider
                        Layout.fillWidth: true
                        text: row.title
                        color: row.selected || row.uiSelected ? Style.textStrong : Style.text
                        font.pixelSize: Style.fontBody
                        elide: Text.ElideRight
                    }

                    // A file not here yet says where it is.
                    ArrivalMark {
                        Layout.maximumWidth: row.width / 2
                        maxWidth: row.width / 2
                        arrival: itemList.panel.session && row.mediaKind >= 0
                                 ? itemList.panel.session.media.arrival(row.mediaKind, row.mediaFile,
                                                                        itemList.panel.session.media.arrivalsRevision)
                                 : ({})
                    }

                    Text {
                        visible: row.isImageFolder && row.images.length > 0
                        text: String(row.images.length)
                        color: row.selected ? Style.countInkSel : Style.textMuted
                        font.pixelSize: Style.fontSmall
                    }

                    Image {
                        visible: row.isLinked
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        source: itemList.panel.iconUrl("chain", row.linkSet >= 0
                                             ? Style.linkSetColor(row.linkSet)
                                             : (row.selected ? Style.textStrong : Style.textHover))
                        sourceSize: Qt.size(14, 14)
                        smooth: true
                        asynchronous: false
                        cache: true
                    }

                }

                // Plays the section's items one after another, or stops
                // them: shown while it plays, and on hover.
                AppButton {
                    id: sectionPlay
                    objectName: "sectionPlay"
                    z: 1
                    visible: row.sectionPlayable && (row.hovered || row.sectionPlaying)
                    anchors.right: parent.right
                    anchors.rightMargin: Style.sectionPlayInset - sectionPlay.width / 2
                    // Level with the title.
                    anchors.verticalCenter: parent.verticalCenter
                    width: Style.btnCompactH
                    hint: row.sectionPlaying ? qsTr("Stop section") : qsTr("Play section")
                    size: "compact"
                    bare: true
                    // As heavy as the chevron at the other end.
                    iconSource: Icons.url(row.sectionPlaying ? "stop" : "play", sectionPlay.ink, 2.5)
                    onClicked: itemList.panel.report(itemList.panel.show.sections.play(row.itemId))
                }

                // The stack it is pinned to, at the end of the row: in the
                // middle of it, beside an entry's two lines as beside one.
                Image {
                    objectName: "stackPin"
                    visible: row.hasStackPin
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    opacity: row.entry && row.entry.neverReached ? 0.55 : 1
                    source: Icons.url(row.stackIcon, row.selected ? Style.textStrong : Style.textHover, 2)
                    sourceSize: Qt.size(14, 14)
                    smooth: true
                    asynchronous: false
                    cache: true
                }

                // An entry's speed and times, or what keeps it from playing.
                Text {
                    objectName: "entryLine"
                    visible: !!row.entry
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 10
                    anchors.rightMargin: row.endInset
                    anchors.bottomMargin: 6
                    text: !row.entry ? ""
                                     : row.entryNote.length ? row.entryNote
                                                            : qsTr("%1 · %2").arg(row.entry.speedText)
                                                                       .arg(row.entry.timesText)
                    color: row.entryNote.length ? Style.textWarning
                                                : (row.selected ? Style.textStrong : Style.textCaption)
                    font.pixelSize: Style.fontSmall
                    elide: Text.ElideRight
                }

                MouseArea {
                    id: rowDrag
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: row.isDivider ? Qt.ArrowCursor : Qt.PointingHandCursor
                    preventStealing: true
                    property bool dragging: false
                    property real pressContentY: 0
                    property real pressLocalX: 0
                    property real pressLocalY: 0

                    onPressed: function(mouse) {
                        itemList.forceActiveFocus()
                        itemList.panel.interacted()
                        rowDrag.dragging = false
                        rowDrag.pressLocalX = mouse.x
                        rowDrag.pressLocalY = mouse.y
                        rowDrag.pressContentY =
                                rowDrag.mapToItem(itemList.contentItem, mouse.x, mouse.y).y
                        itemList.panel.itemSelection.press(row.itemId, mouse.modifiers)
                        if (row.isDivider && mouse.x < 28) {
                            itemList.toggleSection(row.itemId)
                            itemList.reorder.from = -1
                            return
                        }
                        // Chevron hit - expand/collapse instead of drag.
                        if (row.isImageFolder && mouse.x < 28) {
                            itemList.panel.toggleFolderExpanded(row.itemId)
                            itemList.reorder.from = -1
                            return
                        }
                        itemList.currentIndex = row.itemIndex
                        itemList.reorder.press(row.itemIndex)
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed)
                            return
                        if (itemList.panel.itemSelection.marqueeActive) {
                            itemList.panel.itemSelection.updateMarquee(rowDrag, mouse.x, mouse.y)
                            return
                        }
                        const cy = rowDrag.mapToItem(itemList.contentItem, mouse.x, mouse.y).y
                        // Sideways too: the stack tabs may be beside the list.
                        const threshold = Style.dragStart
                        // Not from a chevron press (no row to drag).
                        const sideways = Math.abs(mouse.x - rowDrag.pressLocalX) > threshold
                        if (!rowDrag.dragging && itemList.reorder.from >= 0
                                && (Math.abs(cy - rowDrag.pressContentY) > threshold || sideways)) {
                            rowDrag.dragging = true
                            itemList.panel.itemSelection.keepOnRelease()
                            itemList.startRowDrag(row, rowDrag.pressLocalX, rowDrag.pressLocalY)
                        }
                        if (rowDrag.dragging) {
                            // Over a stack's tab it goes there, or nowhere: no
                            // place in the list.
                            if (itemList.panel.trackRowStackDrop(itemList.reorder.from, rowDrag,
                                                                 mouse.x, mouse.y).length) {
                                itemList.reorder.insertBefore = -1
                                itemList.reorder.placeGhost(itemList.ghost, rowDrag, mouse.x, mouse.y)
                                return
                            }
                            itemList.reorder.follow(cy, rowDrag, mouse.x, mouse.y)
                            const viewY = rowDrag.mapToItem(itemList, mouse.x, mouse.y).y
                            MultiSelect.autoScrollView(itemList, viewY, 28, 12)
                        }
                    }
                    onReleased: function(mouse) {
                        if (itemList.panel.itemSelection.marqueeActive) {
                            itemList.panel.itemSelection.updateMarquee(rowDrag, mouse.x, mouse.y)
                            itemList.panel.itemSelection.endMarquee()
                        } else if (rowDrag.dragging) {
                            itemList.panel.finishItemDrag(!!(mouse.modifiers & Qt.ShiftModifier),
                                                          rowDrag, mouse.x, mouse.y)
                        } else {
                            itemList.endRowDrag()
                            itemList.panel.itemSelection.release()
                        }
                        rowDrag.dragging = false
                        // Let go: a held row out of view goes with it.
                        itemList.currentIndex = -1
                    }
                    onCanceled: {
                        if (itemList.panel.itemSelection.marqueeActive)
                            itemList.panel.itemSelection.endMarquee()
                        itemList.panel.endStackDrop()
                        itemList.endRowDrag()
                        rowDrag.dragging = false
                        itemList.panel.itemSelection.keepOnRelease()
                        itemList.currentIndex = -1
                    }
                    onDoubleClicked: function (mouse) {
                        itemList.panel.itemSelection.selectOnly(row.itemId)
                        itemList.panel.show.live.selectServiceItem(
                            row.itemIndex, !!(mouse.modifiers & Qt.ShiftModifier))
                    }
                }
            }

            Column {
                id: nestedImages
                visible: row.folderOpen
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.topMargin: row.headerH

                Repeater {
                    model: row.images
                    delegate: Rectangle {
                        id: nested
                        required property int index
                        required property string modelData
                        // Not parent.width: a row being torn down has no parent.
                        width: nestedImages.width
                        height: 28
                        color: {
                            const live = row.selected
                                    && itemList.panel.show
                                    && itemList.panel.show.program.imageMode
                                    && itemList.panel.show.program.lineCursor === nested.index
                            if (live)
                                return nestedHover.containsMouse ? Style.lineLiveHover : Style.lineLive
                            return nestedHover.containsMouse ? Style.chipBg : Style.thumbWell
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 28
                            anchors.rightMargin: 8
                            spacing: 6

                            Text {
                                text: (nested.index + 1) + "/" + row.images.length
                                color: Style.textMuted
                                font.pixelSize: Style.fontCaption
                                Layout.preferredWidth: 36
                            }

                            Image {
                                Layout.preferredWidth: 32
                                Layout.preferredHeight: 18
                                source: itemList.panel.session
                                        ? itemList.panel.session.media.mediaThumbUrl(MediaKind.Image, nested.modelData,
                                                                               itemList.panel.session.media.filesRevision)
                                        : ""
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                cache: true
                                sourceSize: Qt.size(64, 36)
                            }

                            Text {
                                Layout.fillWidth: true
                                text: itemList.panel.session
                                      ? (itemList.panel.session.media.mediaFileDisplayName(MediaKind.Image, nested.modelData)
                                         || nested.modelData)
                                      : nested.modelData
                                color: Style.text
                                font.pixelSize: Style.fontSmall
                                elide: Text.ElideRight
                            }

                            ArrivalMark {
                                Layout.maximumWidth: nestedImages.width / 2
                                maxWidth: nestedImages.width / 2
                                arrival: itemList.panel.session
                                         ? itemList.panel.session.media.arrival(MediaKind.Image, nested.modelData,
                                                                                itemList.panel.session.media.arrivalsRevision)
                                         : ({})
                            }
                        }

                        MouseArea {
                            id: nestedHover
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onPressed: itemList.forceActiveFocus()
                            onClicked: {
                                itemList.panel.itemSelection.selectOnly(row.itemId)
                            }
                            onDoubleClicked: function (mouse) {
                                itemList.panel.itemSelection.selectOnly(row.itemId)
                                itemList.panel.show.live.selectServiceItemAtImage(
                                    row.itemIndex, nested.index,
                                    !!(mouse.modifiers & Qt.ShiftModifier))
                            }
                        }
                    }
                }
            }
        }

    MarqueeRect {
        selection: itemList.panel.itemSelection
    }
}
