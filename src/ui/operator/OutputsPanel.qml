pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide
import "../js/MultiSelect.js" as MultiSelect
import "../js/Reorder.js" as Reorder

// The Outputs panel: a card per output switched on, with its icon, its live
// preview and its Freeze, Blank and settings buttons; drag a card's title to
// reorder. Outputs switched off (Settings > Outputs) have no card. A card's
// number, then B or F, blanks or freezes that output alone (Main.qml).
// The panel's frame and title are DockPanel's; the Output window is the
// window's, opened on ``outputSettingsRequested``.
Rectangle {
    id: root
    color: Style.panelBg

    /// The show whose outputs it shows.
    required property ShowConsole show
    /// The card whose number was just pressed, waiting for B or F; -1 for none.
    property int armedIndex: -1
    /// The cards stand side by side and scroll sideways, not one under
    /// another (Layout ▾).
    property bool horizontal: false
    /// A press in the panel: the window ends a search being typed elsewhere.
    signal interacted()
    /// Output ``name``'s gear: open its settings.
    signal outputSettingsRequested(string name)
    /// The new order was not saved: why.
    signal failed(string message)

    function outputNameAt(i) {
        const m = root.show ? root.show.outputsOn : null
        if (!m || i < 0 || i >= outputList.count)
            return ""
        return m.data(m.index(i, 0), OutputListModel.NameRole) || ""
    }

    function finishOutputDrag() {
        // Let go of the card held before the cards change.
        outputList.currentIndex = -1
        const from = outputList.reorder.from
        const insertBefore = outputList.reorder.insertBefore
        outputList.reorder.cancel()
        const to = Reorder.landing(from, insertBefore, outputList.count)
        if (!root.show || to < 0)
            return
        const shown = []
        for (let i = 0; i < outputList.count; ++i)
            shown.push(root.outputNameAt(i))
        const moved = Reorder.moved(shown, from, to)
        // The cards are the outputs on; those off keep their places among them.
        const all = root.show.outputs
        const names = []
        for (let i = 0, next = 0; i < all.rowCount(); ++i) {
            const name = all.data(all.index(i, 0), OutputListModel.NameRole)
            names.push(shown.indexOf(name) >= 0 ? moved[next++] : name)
        }
        const err = root.show.outputSettings.reorderOutputs(names)
        if (err.length)
            root.failed(err)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 8
        // Flush to the panel's foot so a grey pad cannot cover the last
        // preview as the list scrolls.
        anchors.bottomMargin: 0
        spacing: 8

        ListView {
            id: outputList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.show ? root.show.outputsOn : null
            spacing: 8
            orientation: root.horizontal ? ListView.Horizontal : ListView.Vertical
            interactive: !outputList.dragActive
            boundsBehavior: Flickable.StopAtBounds
            // The current card is only the one a press holds: a view keeps
            // its current item made, so a drag that scrolls it far out of
            // view still has its mouse.
            keyNavigationEnabled: false
            highlightFollowsCurrentItem: false
            currentIndex: -1
            // A model given once the view is made makes its first card current.
            onModelChanged: currentIndex = -1
            ScrollBar.vertical: AppScrollBar {}
            ScrollBar.horizontal: AppScrollBar {}

            // A wheel that only rolls up and down scrolls them sideways.
            WheelHandler {
                enabled: root.horizontal && outputList.interactive
                         && outputList.contentWidth > outputList.width
                onWheel: function (event) {
                    const delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
                    const most = outputList.originX + outputList.contentWidth - outputList.width
                    outputList.contentX = Math.max(outputList.originX,
                                                   Math.min(most, outputList.contentX - delta / 2))
                }
            }

            /// The card held by its title, the slot it would drop into, and
            /// its name on the ghost.
            readonly property ReorderDrag reorder: ReorderDrag {
                view: outputList
                count: outputList.count
                onGhostMoved: function (item, x, y) {
                    outputList.reorder.placeGhost(outputGhost, item, x, y)
                }
            }
            /// A card is being dragged.
            readonly property bool dragActive: outputList.reorder.active

            delegate: Item {
                id: cardShell
                required property string name
                required property string outputId
                required property string icon
                required property bool isBlank
                required property bool isFrozen
                required property bool isOpen
                required property real aspect
                required property int index
                /// Its number (1 to 9) was just pressed: the next B or F is this output's.
                readonly property bool armed: root.armedIndex === cardShell.index

                width: root.horizontal ? cardShell.horizontalCardW
                                       : outputList.width - Style.scrollGutter(outputList)
                // Topbar + preview - chrome stays outside the well.
                readonly property int topbarH: 28
                // The card's edge, kept clear on every side so the well cannot
                // paint over it.
                readonly property int frameW: 1
                // A blanked output's name and buttons are dimmed, and its
                // preview is black. Its icon's box is not: an open output's
                // green is the same on every card.
                readonly property real dim: cardShell.isBlank ? 0.7 : 1
                // The preview has the output's shape. In a vertical list it
                // is the well's width wide and no taller than that: a
                // portrait output's stands in the middle of a square well.
                // AppScrollBar keeps the gutter sticky so the height
                // following the width cannot toggle overflow on/off.
                readonly property real previewAspect: cardShell.aspect > 0 ? cardShell.aspect : 16 / 9
                // 26px title band + 1px hairline + frame on top/bottom.
                readonly property int chromeH: (topbarH - 2) + 1 + 2 * frameW
                // In a horizontal list the preview takes the height there is.
                // The scroll bar's room is always kept: a card's width
                // follows its height, so giving the room back would widen the
                // cards and bring the bar back.
                readonly property int previewRoomH:
                    Math.max(24, outputList.height - Style.scrollSize - Style.scrollGap - chromeH)
                // As wide as the shape is at that height, with room for the
                // name and buttons, and no wider than the list.
                readonly property int horizontalCardW:
                    Math.min(outputList.width,
                             Math.max(170, Math.round(previewRoomH * previewAspect) + 2 * frameW))
                // The well is inside the frame.
                readonly property int wellW: width - 2 * cardShell.frameW
                readonly property int previewH: root.horizontal
                    ? Math.min(previewRoomH, Math.round(cardShell.wellW / cardShell.previewAspect))
                    : Math.max(72, Math.round(Math.min(cardShell.wellW,
                                                     cardShell.wellW / cardShell.previewAspect)))
                readonly property int previewW:
                    Math.round(Math.min(cardShell.wellW, cardShell.previewH * cardShell.previewAspect))
                readonly property int cardH: previewH + chromeH
                height: cardH
                readonly property bool isDragging: outputList.reorder.from === cardShell.index
                                                  && outputList.dragActive
                opacity: cardShell.isDragging ? 0.4 : 1

                Rectangle {
                    x: root.horizontal ? -2 : 0
                    y: root.horizontal ? 0 : -2
                    width: root.horizontal ? 3 : parent.width
                    height: root.horizontal ? parent.height : 3
                    radius: 1
                    color: Style.dropIndicator
                    z: 30
                    visible: outputList.dragActive
                             && outputList.reorder.insertBefore === cardShell.index
                }
                Rectangle {
                    x: root.horizontal ? parent.width - 4 : 0
                    y: root.horizontal ? 0 : parent.height - 4
                    width: root.horizontal ? 3 : parent.width
                    height: root.horizontal ? parent.height : 3
                    radius: 1
                    color: Style.dropIndicator
                    z: 30
                    visible: outputList.dragActive
                             && cardShell.index === outputList.count - 1
                             && outputList.reorder.insertBefore === outputList.count
                }

                Rectangle {
                    width: parent.width
                    height: cardShell.cardH
                    color: Style.cardBg
                    border.color: Style.cardEdge
                    border.width: cardShell.frameW
                    radius: Style.radius
                    clip: true

                    Column {
                    anchors.fill: parent
                    anchors.margins: cardShell.frameW

                    // ── Topbar: title + square controls ─────────────────────
                    Rectangle {
                        width: parent.width
                        // Even height so 22px buttons sit in 2px padding (hairline is
                        // a sibling below, not overlaid on this band).
                        height: cardShell.topbarH - 2
                        color: Style.cardTopbar

                        // The output's icon (Output window > General). Its box
                        // is green while the output is open, and the accent
                        // while the card's number (1 to 9) waits for a B or F.
                        Rectangle {
                            id: iconBadge
                            readonly property bool lit: cardShell.armed || cardShell.isOpen
                            anchors.left: parent.left
                            anchors.leftMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            height: 16
                            radius: Style.radiusSmall
                            color: cardShell.armed ? Style.accent
                                   : cardShell.isOpen ? Style.liveGreen : "transparent"
                            border.width: iconBadge.lit ? 0 : 1
                            border.color: Style.cardEdge

                            Image {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                sourceSize: Qt.size(12, 12)
                                source: Icons.url(cardShell.icon,
                                                  iconBadge.lit ? Style.textOnAccent : Style.cardLabel,
                                                  2)
                            }
                        }

                        Text {
                            anchors.left: iconBadge.right
                            anchors.right: ctrlRow.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: 6
                            anchors.rightMargin: 4
                            verticalAlignment: Text.AlignVCenter
                            text: cardShell.name
                            opacity: cardShell.dim
                            color: Style.cardLabel
                            font.pixelSize: Style.fontSmall
                            font.bold: true
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }

                        MouseArea {
                            id: titleDrag
                            anchors.left: parent.left
                            anchors.right: ctrlRow.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            hoverEnabled: true
                            cursorShape: titleDrag.dragging ? Qt.ClosedHandCursor
                                         : (containsMouse ? Qt.OpenHandCursor : Qt.ArrowCursor)
                            preventStealing: true
                            property bool dragging: false
                            property real pressAlong: 0
                            property real pressLocalX: 0
                            property real pressLocalY: 0

                            /// Where ``mouse`` is along the list, in its content.
                            function along(mouse) {
                                const p = titleDrag.mapToItem(outputList.contentItem, mouse.x, mouse.y)
                                return root.horizontal ? p.x : p.y
                            }

                            onPressed: function (mouse) {
                                root.interacted()
                                titleDrag.dragging = false
                                titleDrag.pressLocalX = mouse.x
                                titleDrag.pressLocalY = mouse.y
                                titleDrag.pressAlong = titleDrag.along(mouse)
                                outputList.currentIndex = cardShell.index
                                outputList.reorder.press(cardShell.index)
                            }
                            onPositionChanged: function (mouse) {
                                if (!pressed)
                                    return
                                const at = titleDrag.along(mouse)
                                if (!titleDrag.dragging
                                        && Math.abs(at - titleDrag.pressAlong) > Style.dragStart) {
                                    titleDrag.dragging = true
                                    outputList.reorder.start(cardShell.name, "", 0,
                                                             titleDrag.pressLocalX,
                                                             titleDrag.pressLocalY)
                                }
                                if (titleDrag.dragging) {
                                    outputList.reorder.follow(at, titleDrag, mouse.x, mouse.y)
                                    const p = titleDrag.mapToItem(outputList, mouse.x, mouse.y)
                                    MultiSelect.autoScrollView(outputList, root.horizontal ? p.x : p.y,
                                                               28, 14, root.horizontal)
                                }
                            }
                            onReleased: function (mouse) {
                                if (titleDrag.dragging)
                                    root.finishOutputDrag()
                                else
                                    outputList.reorder.cancel()
                                titleDrag.dragging = false
                                // Let go: a held card out of view goes with it.
                                outputList.currentIndex = -1
                            }
                            onCanceled: {
                                outputList.reorder.cancel()
                                titleDrag.dragging = false
                                outputList.currentIndex = -1
                            }
                        }

                        Row {
                            id: ctrlRow
                            opacity: cardShell.dim
                            anchors.right: parent.right
                            // Match the 2px padding above/below the 22px buttons.
                            anchors.rightMargin: 2
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 3
                            z: 2

                            PreviewCtrlBtn {
                                hint: qsTr("Freeze")
                                icon: "freeze"
                                active: cardShell.isFrozen
                                onClicked: root.show.live.toggleOutputFreeze(cardShell.outputId)
                            }
                            PreviewCtrlBtn {
                                hint: qsTr("Blank")
                                icon: "blank"
                                active: cardShell.isBlank
                                onClicked: root.show.live.toggleOutputBlank(cardShell.outputId)
                            }
                            PreviewCtrlBtn {
                                hint: qsTr("Output settings")
                                icon: "settings"
                                active: false
                                onClicked: root.outputSettingsRequested(cardShell.name)
                            }
                        }
                    }
                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Style.cardHairline
                    }

                    // ── Preview well ────────────────────────────────────────
                    Item {
                        width: parent.width
                        height: cardShell.previewH

                        Rectangle {
                            anchors.fill: parent
                            color: Style.previewWell
                        }

                        OutputPreviewItem {
                            anchors.centerIn: parent
                            width: cardShell.previewW
                            height: cardShell.previewH
                            outputId: cardShell.outputId
                            show: root.show
                        }
                    }
                    }
                } // card
            } // cardShell

            EmptyListNote {
                x: 16
                width: Math.max(0, outputList.width - 32)
                topPadding: 24
                visible: outputList.count === 0
                title: qsTr("No outputs yet")
                hint: qsTr("Nothing is shown until there is one. Add one in Settings › Outputs.")
            }
        }
    }

    // Shared square control - web Feather SVGs, tinted by active state.
    component PreviewCtrlBtn: AppButton {
        property string icon: ""
        property bool active: false
        size: "compact"
        implicitWidth: 24
        implicitHeight: 22
        width: 24
        height: 22
        toggled: active
        toggledKind: icon === "blank" || icon === "freeze" ? icon : ""
        iconSource: Icons.url(icon, ink)
        onPressed: root.interacted()
    }

    // Floating drag ghost for output card reorder (title-bar grab).
    Rectangle {
        id: outputGhost
        visible: outputList.dragActive
        z: 2000
        width: Math.min(outputList.width, 220)
        height: 28
        radius: Style.radius
        opacity: 0.92
        color: Style.cardTopbar
        border.width: 1
        border.color: Style.accent

        Text {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            verticalAlignment: Text.AlignVCenter
            text: outputList.reorder.label
            color: Style.cardLabel
            font.pixelSize: Style.fontCaption
            font.bold: true
            font.letterSpacing: 0.3
            elide: Text.ElideRight
        }
    }

    Component.onCompleted: {
        if (root.show)
            root.show.destinations.refreshDisplays()
    }
}
