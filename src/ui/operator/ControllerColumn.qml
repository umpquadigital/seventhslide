pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/Stacks.js" as Stacks

// The Controller: the focused stack's tabs and options over its well. A stack
// with Preview on shows two wells side by side, its Preview (what is cued)
// and its Program (what is live), with Transition between them (its menu
// takes by a Cut or a Fade instead). The arrow keys and Space drive the
// Program's well until the Preview's is worked; a take, or working the
// Program's, gives them back. In a signage program, Run schedule stands in
// Auto's place, its refusal said under it.
Rectangle {
    id: root
    color: Style.panelBg

    required property SessionFacade session
    /// The show it works.
    required property ShowConsole show
    signal interacted()

    /// The least width the Controller asks of the dock, which keeps the
    /// larger of this and its own least (enough for one well): two wells and
    /// what is between them need more. The panels beside it give way.
    readonly property int minimumWidth: root.previewOn
                                        ? 2 * root.wellMinWidth + root.takeWidth
                                          + 2 * wellRow.spacing + 2 * Style.pad
                                        : 0
    readonly property int wellMinWidth: 300
    readonly property int takeWidth: 120
    /// Under this width the gallery's size control is only its - and +, so
    /// the stack tabs keep their room.
    readonly property int gallerySliderWidth: 520

    /// While on, the wells scroll to what is live whenever it moves: next and
    /// previous, auto-advance, or a line picked on the web remote.
    property bool autoScroll: true
    /// Bumped on autoAdvanceChanged so bindings calling advanceState() re-evaluate.
    property int advanceRev: 0

    readonly property string focusedAdvanceId: show ? (show.stacks.focusedId || "") : ""
    readonly property var focusedAdvance: root.advanceState(root.focusedAdvanceId)
    readonly property bool autoAdvance: !!(focusedAdvance && focusedAdvance.enabled)
    readonly property int autoAdvanceIntervalSec: focusedAdvance ? focusedAdvance.intervalSec : 0
    readonly property bool autoAdvanceLoop: !!(focusedAdvance && focusedAdvance.loop)

    readonly property var advancingStackIds: show ? show.stacks.advancingIds : []

    /// The show is a signage program's: Run schedule is in Auto's place.
    readonly property bool scheduled: !!(root.show && root.show.schedule)
    /// Why Run schedule was refused last; empty once it ran or stopped.
    property string runRefusal: ""
    function runSchedule(on) {
        root.runRefusal = root.show.schedule.setRunning(on)
    }
    onShowChanged: {
        root.runRefusal = ""
        // The keys go back to what is live, as another stack shown has them.
        root.keyedSide = "program"
    }

    /// More than one stack is occupied: the options menu offers to clear the
    /// focused one.
    readonly property bool stackTabsVisible: !!(show && show.stacks.showTabs)

    /// The focused stack's entry (``stacks.occupied``), or null while
    /// nothing is live or cued on it.
    readonly property var focusedEntry: show
            ? Stacks.findById(show.stacks.occupied, show.stacks.focusedId) : null
    /// The focused stack has a Preview: two wells.
    readonly property bool previewOn: {
        if (!show)
            return false
        const stack = Stacks.findById(show.stacks.all, show.stacks.focusedId)
        return !!(stack && stack.preview)
    }
    /// Something is cued in the Preview.
    readonly property bool cued: root.previewOn && !!root.show && root.show.preview.occupied
    /// A take would move something: what is cued goes live, or what is live
    /// goes back to an empty Preview.
    readonly property bool canTake: root.cued || (root.previewOn && !!root.show
                                                  && root.show.program.occupied)
    /// Which well the arrow keys and Space drive: "program" or "preview".
    property string keyedSide: "program"
    /// The well they drive: the Preview's once it is worked, while it holds
    /// something; otherwise what is live.
    readonly property var keyedWell: root.cued && root.keyedSide === "preview"
                                     ? previewWell : programWell

    /// Trade the sides, by the theme's transition (Transition, T): what is
    /// cued goes live, and what was live goes back to the Preview.
    function take() {
        if (!root.canTake)
            return false
        root.keyedSide = "program"
        return root.show.stacks.transition(root.show.stacks.focusedId).length === 0
    }
    /// The same by a transition of its own, ``entry`` ({type, durationMs}):
    /// Transition's menu's Cut or Fade.
    function takeWith(entry) {
        if (!root.canTake)
            return false
        root.keyedSide = "program"
        return root.show.stacks.transitionWith(root.show.stacks.focusedId, entry.type,
                                                  entry.durationMs, "", "").length === 0
    }

    // Another stack: the keys go back to what is live.
    onFocusedAdvanceIdChanged: root.keyedSide = "program"

    // A take trades the sides, from here or the web remote: each well is
    // about to show what the other did, and puts its list where the other's
    // stood, not at the top. Read before either list is reset.
    Connections {
        target: root.show

        function onFocusedSidesSwapping() {
            if (!root.previewOn)
                return
            const live = programWell.scrollState()
            const cued = previewWell.scrollState()
            programWell.receiveScroll(cued)
            previewWell.receiveScroll(live)
        }
    }

    /// A stack's auto-advance settings, every field (``autoAdvanceFor``
    /// fills in the defaults for a stack with none of its own).
    function advanceState(stackId) {
        root.advanceRev
        return root.show ? root.show.stacks.autoAdvanceFor(String(stackId || "")) : null
    }

    /// Blank (or freeze) the stack the column shows, on every output:
    /// Shift+B / Shift+F, as the Program well's Blank and Freeze.
    function toggleStackBlank() {
        programWell.toggleBlank()
    }
    function toggleStackFreeze() {
        programWell.toggleStackFreeze()
    }

    /// Merge ``fields`` into the focused stack's auto-advance settings.
    function patchFocusedAdvance(fields) {
        const id = root.focusedAdvanceId
        if (!id || !root.show)
            return
        const next = Object.assign({}, root.advanceState(id), fields)
        root.show.stacks.setAutoAdvance(id, !!next.enabled, next.intervalSec, !!next.loop)
    }

    /// Scroll the wells to their current lines (the options' Follow live line).
    function followLiveAfterNav(animated) {
        programWell.followLiveAfterNav(animated)
        if (root.previewOn)
            previewWell.followLiveAfterNav(animated)
    }

    /// The arrows and Page keys: a step through the keyed well.
    function navigateNext() {
        return root.keyedWell.navigateNext()
    }
    function navigatePrev() {
        return root.keyedWell.navigatePrev()
    }
    /// Space: play or pause the keyed well's video or audio, if it has any.
    function toggleMedia() {
        root.keyedWell.toggleMedia()
    }

    /// The stack whose tab is under ``mx``, ``my`` of ``mapItem``; "" for
    /// none. The Service panel's row and Library drags drop there.
    function stackTabAt(mapItem, mx, my) {
        return stackStrip.stackAt(mapItem, mx, my)
    }
    /// Light stack ``stackId``'s tab as where a drag would drop; "" for none.
    function lightStackTab(stackId) {
        stackStrip.dropHoverId = stackId
    }

    /// Give up the keys: the address bars show where the pages are again.
    function clearFieldFocus() {
        programWell.clearFieldFocus()
        previewWell.clearFieldFocus()
    }

    Connections {
        target: root.show ? root.show.stacks : null

        function onAutoAdvanceChanged() {
            root.advanceRev += 1
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Style.pad
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            spacing: 8

            // Sized to its text; the stack strip takes the slack.
            Text {
                text: qsTr("Controller")
                color: Style.textBright
                font.pixelSize: Style.fontUi
                font.bold: true
                Layout.rightMargin: 6
                Layout.alignment: Qt.AlignVCenter
            }

            // Stack tabs: every tab shows its icon and name. Tabs fill the strip in
            // stack order and the stacks that don't fit go behind "+N more". The fit
            // reads width and order only, never focus, so focusing a tab restyles
            // it without moving anything.
            ControllerStackStrip {
                id: stackStrip
                column: root
            }

            // The size of a gallery's slides or images: one for both wells.
            ControllerGallerySize {
                objectName: "gallerySize"
                visible: programWell.showsGallery
                         || (root.previewOn && previewWell.showsGallery)
                session: root.session
                gallery: programWell.showsGallery ? programWell.gallery : previewWell.gallery
                compact: root.width < root.gallerySliderWidth
                Layout.alignment: Qt.AlignVCenter
                onInteracted: root.interacted()
            }

            // Auto-advance; in a signage program, Run schedule in its place:
            // its schedule says what advances.
            AppButton {
                visible: !root.scheduled
                size: "compact"
                label: qsTr("Auto")
                iconSource: Icons.url("advance", ink)
                toggled: root.autoAdvance
                enabled: !!root.show && root.focusedAdvanceId.length > 0
                Layout.alignment: Qt.AlignVCenter
                onPressed: root.interacted()
                onClicked: root.patchFocusedAdvance({ enabled: !root.autoAdvance })
            }
            AppButton {
                objectName: "runScheduleButton"
                visible: root.scheduled
                size: "compact"
                label: qsTr("Run")
                hint: qsTr("Run schedule")
                iconSource: Icons.url("play", ink, 2)
                toggled: root.scheduled && root.show.schedule.running
                toggledKind: "on"
                Layout.alignment: Qt.AlignVCenter
                onPressed: root.interacted()
                onClicked: root.runSchedule(!root.show.schedule.running)
            }

            // A program's entries each play on their own stack: nothing is
            // sent to an armed one.
            StackTargetButton {
                objectName: "stackTargetButton"
                show: root.show
                visible: active && !root.scheduled
                Layout.alignment: Qt.AlignVCenter
            }

            // Not for a signage program, which plays by its schedule.
            ControllerMessageButton {
                objectName: "messageButton"
                visible: !root.scheduled
                show: root.show
                Layout.alignment: Qt.AlignVCenter
                onPressed: root.interacted()
            }

            // Options menu: follow live line and auto-advance timing.
            AppButton {
                id: optsBtn
                hint: qsTr("Options")
                size: "compact"
                z: 20
                Layout.alignment: Qt.AlignVCenter
                toggled: ctrlMenu.visible
                iconSource: Icons.url("more", ink)
                onPressed: root.interacted()
                onClicked: ctrlMenu.toggle()

                ControllerOptionsMenu {
                    id: ctrlMenu
                    objectName: "controllerOptionsMenu"
                    column: root
                    button: optsBtn
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.scheduled && root.runRefusal.length > 0
            wrapMode: Text.WordWrap
            text: root.runRefusal
            textFormat: Text.PlainText
            color: Style.textWarning
            font.pixelSize: Style.fontSmall
        }

        // What is live needs files still on their way here.
        ControllerArrivalNote {
            Layout.fillWidth: true
            session: root.session
            show: root.show
        }

        RowLayout {
            id: wellRow
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            ControllerWell {
                id: previewWell
                objectName: "previewWell"
                visible: root.previewOn
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 0
                Layout.minimumWidth: root.wellMinWidth
                session: root.session
                show: root.show
                view: root.show ? root.show.preview : null
                stackEntry: root.focusedEntry
                autoScroll: root.autoScroll
                keyed: root.keyedWell === previewWell
                onInteracted: {
                    root.keyedSide = "preview"
                    root.interacted()
                }
            }

            ControllerTakeColumn {
                visible: root.previewOn
                Layout.preferredWidth: root.takeWidth
                Layout.fillHeight: true
                column: root
            }

            ControllerWell {
                id: programWell
                objectName: "programWell"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 0
                Layout.minimumWidth: root.previewOn ? root.wellMinWidth : 0
                session: root.session
                show: root.show
                view: root.show ? root.show.program : null
                stackEntry: root.focusedEntry
                autoScroll: root.autoScroll
                keyed: root.keyedWell === programWell
                onInteracted: {
                    root.keyedSide = "program"
                    root.interacted()
                }
            }
        }
    }
}
