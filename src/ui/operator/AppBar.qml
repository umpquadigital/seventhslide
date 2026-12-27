pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The bar along the bottom of the operator window. An output's state shows on
// its card in the Outputs panel, not here.
Rectangle {
    id: bar

    required property SessionFacade session
    /// The library show: the Live switch is its outputs'.
    required property ShowConsole libraryShow
    required property DockLayout layout
    /// This computer's sync; null when it is off.
    property SyncController sync: null
    /// Settings asked for, on its page ``page``.
    signal settingsRequested(string page)
    /// The Collaboration window asked for.
    signal collaborationRequested()
    /// A press on the bar: the window ends a search being typed elsewhere.
    signal interacted()

    /// Work running or waiting in the background: the ring shows while there
    /// is any.
    readonly property bool importing: bar.session.media.importing
    readonly property bool exporting: bar.session.exporter.exporting
    readonly property bool converting: bar.session.convert.jobs.length > 0
    readonly property bool downloading: bar.session.download.jobs.length > 0
    /// A PowerPoint presentation's slides being made and brought in.
    readonly property bool presenting: bar.session.powerPoint.jobs.length > 0
    /// A Freeform file or a service's package being read or brought in.
    readonly property bool bringing: bar.session.freeformImport.busy
    /// The libraries joined here that have not all come yet
    /// (``SyncController.libraryStates``, ``arriving``), by name: each its
    /// ``title`` (name), ``note`` (its state in words), ``trouble``, and
    /// ``progress`` once how far it has come is known (``measured``).
    readonly property var joins: Object.values(bar.sync?.libraryStates ?? {})
        .filter(state => state.arriving)
        .map(state => ({ title: state.name, running: true, note: state.text, trouble: !!state.trouble,
                         progress: state.progress, measured: state.progress !== undefined }))
        .sort((a, b) => a.title.localeCompare(b.title))
    readonly property bool joining: bar.joins.length > 0
    /// How many kinds of work are going on, for the button's words.
    readonly property int workKinds: [bar.importing, bar.exporting, bar.converting, bar.downloading,
                                      bar.presenting, bar.bringing, bar.joining].filter(on => on).length
    readonly property bool working: bar.workKinds > 0
    /// 0 to 1 across all of it: each conversion, download, presentation and
    /// library being joined counting once, and imports, then exports, once
    /// between them. A library being joined counts not at all until how far
    /// it has come is known: as 0, the ring would fall back when one starts.
    readonly property real workProgress: {
        const parts = [
            [bar.importing ? 1 : 0, bar.session.media.importProgress],
            [bar.exporting ? 1 : 0, bar.session.exporter.progress],
            [bar.session.convert.jobs.length, bar.session.convert.progress],
            [bar.session.download.jobs.length, bar.session.download.progress],
            [bar.session.powerPoint.jobs.length, bar.session.powerPoint.progress],
            [bar.bringing ? 1 : 0, bar.session.freeformImport.progress],
            ...bar.joins.filter(join => join.measured).map(join => [1, join.progress])
        ]
        const all = parts.reduce((sum, [count]) => sum + count, 0)
        return all > 0 ? parts.reduce((sum, [count, progress]) => sum + count * progress, 0) / all : 0
    }

    /// Families text asks for that the library has no font for, shown in a
    /// stand-in.
    readonly property int missingFonts: bar.session.fonts.missing.length

    /// The open library's and profile's names, for the left button.
    readonly property string libraryName: bar.session.libraries.activeName
    readonly property string profileName: bar.session.profiles.activeName
    /// The open library's sync state (``SyncController.libraryStates``);
    /// empty when it is not synced.
    readonly property var syncState: bar.sync?.libraryStates[bar.session.libraries.activeId] ?? ({})
    /// Its sync is under way: sending, downloading, or any file going either
    /// way. The icon turns; it keeps on for a moment after (``syncHold``), so
    /// a short sync does not flicker.
    readonly property bool syncUnderWay: ["starting", "joining", "downloading", "sending", "refreshing"]
                                         .includes(bar.syncState.state)
                                         || (bar.syncState.state === "uptodate" && !!bar.syncState.active)
    readonly property bool syncing: bar.syncUnderWay
                                    || (syncHold.running && bar.syncState.state === "uptodate")
    onSyncUnderWayChanged: if (!bar.syncUnderWay) syncHold.restart()
    /// How its sync stands, in a word or two; Settings › Sync says it whole.
    readonly property string syncLabel: {
        switch (bar.syncState.state || "") {
        case "":
            return ""
        case "removed":
            return qsTr("Removed")
        case "problem":
            return qsTr("Sync problem")
        case "full":
            return qsTr("Over size limit")
        case "missing":
            return qsTr("%n file(s) missing", "", bar.syncState.missing)
        case "blocked":
            return qsTr("Sync held up")
        case "apart":
            return qsTr("Apart too long")
        case "elsewhere":
            return qsTr("Waiting for %n file(s)", "", bar.syncState.elsewhere)
        case "starting":
            return qsTr("Starting")
        case "joining":
            return qsTr("Getting the library")
        case "paused":
            return qsTr("Paused")
        case "waiting":
            return qsTr("Not connected")
        }
        return bar.syncing ? qsTr("Syncing") : qsTr("Up to date")
    }

    Timer {
        id: syncHold
        interval: 1200
    }

    /// The panels Layout ▾ shows and hides, in the order it lists them;
    /// ``orientable``, one that can be horizontal or vertical.
    readonly property var panelChoices: [
        { id: "service", label: qsTr("Service") },
        { id: "library", label: qsTr("Library") },
        { id: "outputs", label: qsTr("Outputs"), orientable: true },
        { id: "mixer", label: qsTr("Audio Mixer"), orientable: true },
        { id: "timers", label: qsTr("Timers") }
    ]

    implicitHeight: Style.appBarH
    color: Style.appBarBg

    EdgeRule {
        atTop: true
        color: Style.border
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: 1
        spacing: 4

        BarButton {
            icon: "database"
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("library")

            Text {
                visible: bar.libraryName.length > 0
                text: bar.libraryName
                textFormat: Text.PlainText
                color: Style.textSoft
                font.pixelSize: Style.fontSmall
                font.weight: Font.DemiBold
            }
            StatusBadge {
                visible: bar.session.readOnly
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("View only")
            }
            Text {
                visible: bar.libraryName.length > 0 && bar.profileName.length > 0
                text: "/"
                color: Style.textFaint
                font.pixelSize: Style.fontSmall
            }
            Text {
                visible: bar.profileName.length > 0
                text: bar.profileName
                textFormat: Text.PlainText
                color: Style.textCaption
                font.pixelSize: Style.fontSmall
            }
        }

        // A synced library's sync: how it stands in a word or two. Opens
        // Settings › Sync, which says it whole.
        BarButton {
            objectName: "syncButton"
            visible: !!bar.syncState.state
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("sync")

            Glyph {
                objectName: "syncIcon"
                anchors.verticalCenter: parent.verticalCenter
                side: 13
                source: Icons.url("sync", bar.syncState.trouble ? Style.textWarning
                                          : bar.syncState.state === "uptodate" && !bar.syncing
                                            ? Style.runningDot : Style.textCaption)
                // Turning while under way; a turn begun is finished.
                RotationAnimation on rotation {
                    running: bar.syncing
                    from: 0
                    to: 360
                    duration: 1200
                    loops: Animation.Infinite
                    alwaysRunToEnd: true
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: bar.syncLabel
                color: bar.syncState.trouble ? Style.textWarning : Style.textCaption
                font.pixelSize: Style.fontSmall
            }
        }

        // Live: its dot lit red while the enabled destinations send. Turning it
        // off while something is sending asks first.
        BarButton {
            id: liveButton
            objectName: "liveButton"
            readonly property bool liveOn: bar.libraryShow.destinations.liveOn
            enabled: bar.session.ready
            onClicked: {
                const destinations = bar.libraryShow.destinations
                if (!liveButton.liveOn)
                    destinations.setLiveOn(true)
                else if (destinations.liveOffStops())
                    liveOffConfirm.open = true
                else
                    destinations.setLiveOn(false)
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 8
                height: 8
                radius: 4
                color: liveButton.liveOn ? Style.liveDot : "transparent"
                border.width: liveButton.liveOn ? 0 : 1
                border.color: Style.textCaption
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Live")
                color: Style.textCaption
                font.pixelSize: Style.fontSmall
            }
        }

        // Text showing in something other than its font. Opens Settings › Fonts,
        // where they are added.
        BarButton {
            objectName: "fontsButton"
            icon: "textBox"
            label: qsTr("%n font(s) missing", "", bar.missingFonts)
            ink: Style.textWarning
            visible: bar.missingFonts > 0
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("fonts")
        }

        // Imports, exports, conversions, downloads and libraries being joined: a
        // ring filling across them all, the list above it.
        BarButton {
            id: jobsButton
            objectName: "jobsButton"
            visible: bar.working
            on: jobsMenu.visible
            onClicked: jobsMenu.toggle()

            ProgressRing {
                anchors.verticalCenter: parent.verticalCenter
                value: bar.workProgress
                track: jobsButton.on ? Style.btnEdgeHover : Style.controlEdge
                ink: jobsButton.on ? Style.textOnAccent : Style.focusEdge
            }
            // What is going on, without how far: the list says that, where it is
            // known.
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    if (bar.workKinds > 1)
                        return bar.workKinds === 2 && bar.converting && bar.downloading
                               ? qsTr("Converting and downloading") : qsTr("Working")
                    if (bar.importing || bar.bringing || bar.presenting)
                        return qsTr("Importing")
                    if (bar.exporting)
                        return qsTr("Exporting")
                    if (bar.converting) {
                        const n = bar.session.convert.jobs.length
                        return n > 1 ? qsTr("Converting %n file(s)", "", n) : qsTr("Converting")
                    }
                    if (bar.joining) {
                        const n = bar.joins.length
                        return n > 1 ? qsTr("Joining %n libraries", "", n) : qsTr("Joining a library")
                    }
                    const n = bar.session.download.jobs.length
                    return n > 1 ? qsTr("Downloading %n link(s)", "", n) : qsTr("Downloading")
                }
                color: jobsButton.on ? Style.textOnAccent : Style.textCaption
                font.pixelSize: Style.fontSmall
            }
        }
    }

    AppDialog {
        id: liveOffConfirm
        objectName: "liveOffConfirm"
        title: qsTr("Turn Live off?")
        blurb: qsTr("Destinations that follow Live stop sending until it is turned back on.")
        // A question and a line: the narrow card, so the buttons sit under
        // the words instead of far off to the right.
        cardWidth: Style.modalNarrowW
        acceptLabel: qsTr("Turn off")
        danger: true
        onAccepted: bar.libraryShow.destinations.setLiveOn(false)
    }

    AppMenu {
        id: jobsMenu
        objectName: "jobsMenu"
        anchorItem: jobsButton
        minWidth: 340

        // Imports and exports say only how far they are across them all, and
        // have no × here.
        JobRow {
            visible: bar.importing
            modelData: ({ title: qsTr("Importing media"), running: true,
                          progress: bar.session.media.importProgress })
            stoppable: false
        }
        JobRow {
            visible: bar.exporting
            modelData: ({ title: qsTr("Exporting"), running: true,
                          progress: bar.session.exporter.progress })
            stoppable: false
        }
        // A Freeform import can be stopped: it leaves nothing behind.
        JobRow {
            objectName: "freeformImportJob"
            visible: bar.bringing
            modelData: ({ id: 0, title: qsTr("Importing a Freeform file"), running: true,
                          progress: bar.session.freeformImport.progress })
            onStopRequested: bar.session.freeformImport.cancel()
        }
        MenuRule {
            visible: (bar.importing || bar.exporting || bar.bringing) && (bar.converting || bar.downloading)
        }
        MenuHeading {
            visible: bar.converting
            text: qsTr("Converting")
        }
        Repeater {
            model: bar.session.convert.jobs
            delegate: JobRow {
                onStopRequested: id => bar.session.convert.cancelConversion(id)
            }
        }
        MenuRule {
            visible: bar.converting && bar.downloading
        }
        MenuHeading {
            visible: bar.downloading
            text: qsTr("Downloading")
        }
        Repeater {
            model: bar.session.download.jobs
            delegate: JobRow {
                onStopRequested: id => bar.session.download.cancelDownload(id)
            }
        }
        MenuRule {
            visible: bar.presenting && bar.workKinds > 1
        }
        MenuHeading {
            visible: bar.presenting
            text: qsTr("Importing from PowerPoint")
        }
        Repeater {
            model: bar.session.powerPoint.jobs
            delegate: JobRow {
                onStopRequested: id => bar.session.powerPoint.cancelImport(id)
            }
        }
        MenuRule {
            visible: bar.joining && bar.workKinds > 1
        }
        MenuHeading {
            visible: bar.joining
            text: qsTr("Joining")
        }
        // Each with its state, and how far it has come once that is known;
        // stopped from Libraries & Profiles (Stop syncing), not here.
        Repeater {
            model: bar.joins
            delegate: JobRow {
                stoppable: false
            }
        }
    }

    Row {
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: 1
        spacing: 4

        BarButton {
            id: layoutButton
            objectName: "layoutButton"
            icon: "layout"
            label: qsTr("Layout")
            on: bar.layout.editMode
            caret: true
            menuOpen: layoutMenu.visible
            onClicked: layoutMenu.toggle()
        }
        // The open library's shared log, while it syncs.
        BarButton {
            objectName: "collaborationButton"
            icon: "users"
            label: qsTr("Collaboration")
            visible: !!bar.sync && bar.sync.log.available
            dot: !!bar.sync && bar.sync.log.unread
            enabled: bar.session.ready
            onClicked: bar.collaborationRequested()
        }
        // A newer SeventhSlide. It only waits here: nothing opens by itself
        // during a service.
        BarButton {
            objectName: "updateButton"
            icon: "download"
            label: qsTr("Update available")
            dot: true
            visible: bar.session.updates.available
                     && !bar.session.updates.installed
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("tools")
        }
        // A newer build of the app's own yt-dlp, found by a check. Like the
        // app's, it only waits here, for Settings' Update button.
        BarButton {
            objectName: "ytdlpUpdateButton"
            icon: "download"
            label: qsTr("yt-dlp update")
            dot: true
            visible: bar.session.tools.ytdlp.available
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("tools")
        }
        BarButton {
            icon: "settings"
            label: qsTr("Settings")
            enabled: bar.session.ready
            onClicked: bar.settingsRequested("general")
        }
    }

    AppMenu {
        id: layoutMenu
        objectName: "layoutMenu"
        anchorItem: layoutButton
        alignRight: true

        MenuItemRow {
            checkable: true
            several: true
            checked: bar.layout.editMode
            label: qsTr("Edit mode")
            onTriggered: {
                layoutMenu.close()
                bar.layout.editMode = !bar.layout.editMode
            }
        }
        MenuRule {}
        MenuHeading {
            text: qsTr("Panels")
        }
        Repeater {
            model: bar.panelChoices
            delegate: PanelRow {}
        }
        MenuRule {}
        MenuItemRow {
            icon: "reset"
            label: qsTr("Reset layout")
            onTriggered: {
                layoutMenu.close()
                bar.layout.reset()
            }
        }
    }

    MenuFlyout {
        id: orientationFlyout
        readonly property string panelId: orientationFlyout.row
                                          ? (orientationFlyout.row as PanelRow).modelData.id : ""
        readonly property bool horizontal: bar.layout.horizontal.indexOf(orientationFlyout.panelId) >= 0

        MenuItemRow {
            checkable: true
            checked: orientationFlyout.horizontal
            label: qsTr("Horizontal")
            onTriggered: bar.layout.setHorizontal(orientationFlyout.panelId, true)
        }
        MenuItemRow {
            checkable: true
            checked: !orientationFlyout.horizontal
            label: qsTr("Vertical")
            onTriggered: bar.layout.setHorizontal(orientationFlyout.panelId, false)
        }
    }

    // A panel in Layout ▾ (one of ``panelChoices``).
    component PanelRow: MenuItemRow {
        id: panelRow
        required property var modelData
        checkable: true
        several: true
        checked: bar.layout.hidden.indexOf(panelRow.modelData.id) < 0
        label: panelRow.modelData.label
        flyout: panelRow.modelData.orientable ? orientationFlyout : null
        onTriggered: bar.layout.setShown(panelRow.modelData.id, !panelRow.checked)
    }

    // A flat button for the bar: an icon and ``label`` in ``ink``, what is
    // declared inside, and a caret when it opens a menu; blue while ``on``.
    // ``dot`` marks the icon's corner, for something waiting behind it.
    component BarButton: Rectangle {
        id: button
        property string icon: ""
        property string label: ""
        property color ink: Style.textCaption
        property bool on: false
        property bool caret: false
        property bool dot: false
        /// Its menu is showing: it stays lit.
        property bool menuOpen: false
        readonly property bool lit: buttonArea.containsMouse || button.menuOpen
        default property alias content: contentRow.data
        signal clicked()

        implicitWidth: contentRow.implicitWidth + 16 + (button.caret ? 11 : 0)
        implicitHeight: Style.btnCompactH
        radius: Style.radiusSmall
        opacity: enabled ? 1 : 0.5
        color: button.on ? Style.accent
             : (button.lit ? Style.ghostHover : "transparent")
        border.color: button.on ? Style.btnPrimaryEdge : "transparent"

        Row {
            id: contentRow
            x: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            Glyph {
                visible: button.icon.length > 0
                anchors.verticalCenter: parent.verticalCenter
                side: 13
                source: button.icon.length
                        ? Icons.url(button.icon, button.on ? Style.textOnAccent : button.ink)
                        : ""

                // Over the corner, a ring of the button's own colour parting
                // it from the glyph.
                Rectangle {
                    visible: button.dot
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.rightMargin: -3
                    anchors.topMargin: -3
                    width: 9
                    height: 9
                    radius: 4.5
                    color: Style.unreadDot
                    border.color: button.lit ? Qt.tint(Style.appBarBg, Style.ghostHover)
                                                           : Style.appBarBg
                }
            }
            Text {
                visible: button.label.length > 0
                text: button.label
                color: button.on ? Style.textOnAccent : button.ink
                font.pixelSize: Style.fontSmall
            }
        }
        Glyph {
            visible: button.caret
            anchors.left: contentRow.right
            anchors.leftMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            side: 9
            source: Icons.url("chevronDown", button.on ? Style.textOnAccent : Style.textCaption, 2.5)
        }
        ClickArea {
            id: buttonArea
            onPressed: bar.interacted()
            onClicked: button.clicked()
        }
    }

    // One piece of work in the list: its name, a note under it where it has
    // one, how far it is (or Waiting) and a bar where that is known
    // (``measured``), and × to stop it (``stopRequested``) where it can be.
    component JobRow: Item {
        id: job
        required property var modelData
        property bool stoppable: true
        /// A line or more under the name: what is going on, or what is wrong
        /// (the job's ``trouble``).
        readonly property string note: job.modelData.note ?? ""
        /// How far it is is known: when not, no percentage and no bar.
        readonly property bool measured: job.modelData.measured ?? true
        signal stopRequested(var id)
        readonly property bool running: !!job.modelData.running
        readonly property real value: job.modelData.progress || 0
        // By the note, not the line's visible: in the list while it is closed,
        // nothing is visible, and the list is placed by the rows' heights.
        readonly property real noteHeight: job.note.length > 0 ? noteText.height + 2 : 0

        width: parent ? parent.width : implicitWidth
        implicitWidth: 332
        implicitHeight: (job.running && job.measured ? 40 : 30) + job.noteHeight

        Text {
            id: title
            anchors.left: parent.left
            anchors.leftMargin: Style.menuInset
            anchors.right: status.left
            anchors.rightMargin: 8
            y: 7
            text: job.modelData.title
            textFormat: Text.PlainText
            color: job.running ? Style.text : Style.textSoft
            font.pixelSize: Style.fontBody
            elide: Text.ElideMiddle
        }
        Text {
            id: status
            anchors.right: job.stoppable ? stop.left : parent.right
            anchors.rightMargin: job.stoppable ? 4 : Style.menuInset
            anchors.baseline: title.baseline
            text: !job.measured ? ""
                  : job.running ? qsTr("%1%").arg(Math.round(job.value * 100)) : qsTr("Waiting")
            color: job.running ? Style.textCaption : Style.textFaint
            font.pixelSize: Style.fontSmall
            font.features: { "tnum": 1 }
        }
        Text {
            id: noteText
            visible: job.note.length > 0
            anchors.left: title.left
            anchors.right: parent.right
            anchors.rightMargin: Style.menuInset
            anchors.top: title.bottom
            anchors.topMargin: 2
            text: job.note
            textFormat: Text.PlainText
            color: job.modelData.trouble ? Style.textWarning : Style.textCaption
            font.pixelSize: Style.fontSmall
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        // A light ×, as a menu's own glyphs are, lit under the pointer.
        Rectangle {
            id: stop
            visible: job.stoppable
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: title.verticalCenter
            width: 20
            height: 20
            radius: Style.radiusSmall
            color: stopArea.containsMouse ? Style.menuHover : "transparent"
            Glyph {
                anchors.centerIn: parent
                side: 9
                source: Icons.url("close", stopArea.containsMouse ? Style.text : Style.textCaption,
                                  2.5)
            }
            ClickArea {
                id: stopArea
                onClicked: job.stopRequested(job.modelData.id)
            }
        }
        Rectangle {
            visible: job.running && job.measured
            anchors.left: parent.left
            anchors.leftMargin: Style.menuInset
            anchors.right: parent.right
            anchors.rightMargin: Style.menuInset
            y: 29 + job.noteHeight
            height: 3
            radius: 1.5
            color: Style.controlEdge
            Rectangle {
                width: parent.width * Math.max(0, Math.min(1, job.value))
                height: parent.height
                radius: parent.radius
                color: Style.focusEdge
            }
        }
    }
}
