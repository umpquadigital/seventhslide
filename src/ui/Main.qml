pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "js/ListKeys.js" as ListKeys

Window {
    id: root
    width: 1280
    height: 720
    visible: true
    title: qsTr("SeventhSlide")
    color: Style.pageBg

    // Handed over by main() (and by the UI tests) before the window loads.
    required property SessionFacade session
    required property RemoteController remote
    /// This computer's sync; null when it is off (and in tests).
    property SyncController sync: null

    /// The show the operator panels work: the library show, or a second show
    /// while one is open.
    readonly property ShowConsole show: root.session ? root.session.shownShow : null
    /// The library show. Global Blank and Freeze and the Live switch are its,
    /// whatever show is shown; so are the songs the dialogs edit.
    readonly property ShowConsole libraryShow: root.session ? root.session.libraryShow : null

    /// Something else was worked: the library's search and the controller's
    /// address bar give up the keys, so the operator's shortcuts work again.
    function blurFields() {
        libraryPanel.clearFieldFocus()
        controller.clearFieldFocus()
    }

    /// The Controller was worked (a press, a step through its slides, its
    /// media played or paused) or the window's own space pressed: a library
    /// tab or the rundown gives up the list keys, so Return there sends
    /// nothing again; the library panel holds the keys, as when nothing was
    /// picked.
    function dropListKeys() {
        if (libraryPanel.activeTab.activeFocus || servicePanel.hasListKeys)
            libraryPanel.forceActiveFocus()
    }

    /// Where the panels sit, kept on this computer.
    DockLayout {
        id: dockLayout
    }

    // Operator shortcuts. Window shortcuts win over the focused item's keys, so
    // they stand down while a modal is open: there the keys belong to the modal
    // (arrows nudge the selected object) and must not move the live output.
    // Left/Right (and aliases) go through the controller so "Follow live line"
    // only runs for intentional next/prev - not for clicking a line.
    readonly property bool operatorKeysEnabled: !!root.session && !Modals.open

    Component.onCompleted: Modals.overLive = true

    Shortcut {
        sequences: ["Right", "Down", "PgDown"]
        enabled: root.operatorKeysEnabled
        onActivated: controller.navigateNext()
    }
    Shortcut {
        sequences: ["Left", "Up", "PgUp"]
        enabled: root.operatorKeysEnabled
        onActivated: controller.navigatePrev()
    }
    // Play or pause, once however long it is held.
    Shortcut {
        sequence: "Space"
        autoRepeat: false
        enabled: root.operatorKeysEnabled
        onActivated: controller.toggleMedia()
    }
    // Transition: what is cued on the focused stack goes live, and what was
    // live goes back to its Preview, by its theme's transition.
    Shortcut {
        sequence: "T"
        enabled: root.operatorKeysEnabled
        onActivated: controller.take()
    }

    // Blank and Freeze. B / F: every output not exempt from global blank and
    // freeze. Shift+B / Shift+F: the stack the controller shows, on every
    // output. An output's number (its card's place, 1 to 9), then B or F: that
    // output alone. Shift+Esc lifts every blank and freeze.
    /// The card whose number was pressed, waiting for B or F; -1 for none.
    /// It waits only a moment, so a stray number cannot redirect a later B.
    property int armedOutput: -1

    function armOutput(index) {
        const outputs = root.show.outputsOn
        if (index >= outputs.rowCount()) {
            root.disarmOutput()
            return
        }
        root.armedOutput = index
        armedOutputTimer.restart()
    }

    function disarmOutput() {
        root.armedOutput = -1
        armedOutputTimer.stop()
    }

    /// B or F: the armed output's, else the library show's global one.
    function blankOrFreeze(freeze) {
        const index = root.armedOutput
        root.disarmOutput()
        if (index < 0) {
            if (freeze)
                root.libraryShow.live.toggleGlobalFreeze()
            else
                root.libraryShow.live.toggleGlobalBlank()
            return
        }
        const live = root.show.live
        const outputs = root.show.outputsOn
        const id = outputs.data(outputs.index(index, 0), OutputListModel.IdRole) || ""
        if (freeze)
            live.toggleOutputFreeze(id)
        else
            live.toggleOutputBlank(id)
    }

    Timer {
        id: armedOutputTimer
        interval: 1500
        onTriggered: root.armedOutput = -1
    }
    Instantiator {
        model: 9
        delegate: Shortcut {
            id: digitKey
            required property int index
            sequence: String(digitKey.index + 1)
            enabled: root.operatorKeysEnabled
            onActivated: root.armOutput(digitKey.index)
        }
    }
    Shortcut {
        sequence: "B"
        enabled: root.operatorKeysEnabled
        onActivated: root.blankOrFreeze(false)
    }
    Shortcut {
        sequence: "F"
        enabled: root.operatorKeysEnabled
        onActivated: root.blankOrFreeze(true)
    }
    Shortcut {
        sequence: "Shift+B"
        enabled: root.operatorKeysEnabled
        onActivated: {
            root.disarmOutput()
            controller.toggleStackBlank()
        }
    }
    Shortcut {
        sequence: "Shift+F"
        enabled: root.operatorKeysEnabled
        onActivated: {
            root.disarmOutput()
            controller.toggleStackFreeze()
        }
    }
    // The system's own key for an app's settings: Command+, on macOS, where
    // people expect it; none on Windows, where there is no such key.
    Shortcut {
        sequences: [StandardKey.Preferences]
        enabled: root.operatorKeysEnabled && root.session.ready
        onActivated: root.settings().openDialog()
    }
    Shortcut {
        sequence: "Shift+Esc"
        enabled: root.operatorKeysEnabled
        onActivated: {
            root.disarmOutput()
            root.libraryShow.live.clearBlankFreeze()
        }
    }

    // Click-away blur as a *parent* of the chrome (not a top overlay). Children
    // receive hover/press first, so cursorShape on buttons and fields still works.
    // Blank areas with no child MouseArea bubble here and blur the fields.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onPressed: function (mouse) {
            const focused = root.activeFocusItem
            if (focused) {
                const local = mapToItem(focused, mouse.x, mouse.y)
                if (local.x >= 0 && local.y >= 0
                        && local.x < focused.width && local.y < focused.height) {
                    return
                }
            }
            root.blurFields()
            root.dropListKeys()
        }
        // The add key (ListKeys.isAdd) adds the library's selection to the
        // service from the library, its search field or the rundown.
        Keys.onPressed: function (event) {
            if (ListKeys.isAdd(event) && (libraryPanel.hasKeys || servicePanel.hasListKeys)
                    && libraryPanel.visible && libraryPanel.canAdd) {
                libraryPanel.toolAdd()
                event.accepted = true
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // The Controller, with the Service, Library, Outputs, Audio Mixer
            // and Timers panels docked round it.
            DockArea {
                id: dock
                Layout.fillWidth: true
                Layout.fillHeight: true
                layout: dockLayout
                controllerMinWidth: controller.minimumWidth

                ControllerColumn {
                    id: controller
                    readonly property var place: dock.geometry.places.controller ?? null
                    x: controller.place ? controller.place.x : 0
                    y: controller.place ? controller.place.y : 0
                    width: controller.place ? controller.place.width : 0
                    height: controller.place ? controller.place.height : 0
                    session: root.session
                    show: root.show
                    onInteracted: {
                        root.blurFields()
                        root.dropListKeys()
                    }
                }

                DockPanel {
                    area: dock
                    dockId: "service"
                    title: qsTr("Service")

                    ServicePanel {
                        id: servicePanel
                        anchors.fill: parent
                        session: root.session
                        show: root.show
                        controllerColumn: controller
                        onInteracted: root.blurFields()
                        onFailed: message => operationErrorDialog.tell(message)
                        onDropIncoming: dockLayout.setCollapsed("service", false)
                    }
                }

                DockPanel {
                    area: dock
                    dockId: "library"
                    title: qsTr("Library")

                    LibraryPanel {
                        id: libraryPanel
                        anchors.fill: parent
                        session: root.session
                        show: root.show
                        serviceHost: servicePanel
                        onRequestSaveAsFreeform: function (songId, name) {
                            root.saveAsFreeform().prepareSong(songId)
                            root.saveAsFreeform().ask(name)
                        }
                        onRequestSaveBibleAsFreeform: function (verseStart, verseEnd, name) {
                            root.saveAsFreeform().prepareBible(verseStart, verseEnd)
                            root.saveAsFreeform().ask(name)
                        }
                        onRequestSaveImagesAsFreeform: function (files, folders, name) {
                            root.saveAsFreeform().prepareImages(files, folders)
                            root.saveAsFreeform().ask(name)
                        }
                    }
                }

                DockPanel {
                    area: dock
                    dockId: "outputs"
                    title: qsTr("Outputs")

                    OutputsPanel {
                        anchors.fill: parent
                        show: root.show
                        armedIndex: root.armedOutput
                        horizontal: dockLayout.horizontal.indexOf("outputs") >= 0
                        onInteracted: root.blurFields()
                        onOutputSettingsRequested: name => root.outputEditor().openFor(root.show, name)
                        onFailed: message => operationErrorDialog.tell(message)
                    }
                }

                DockPanel {
                    area: dock
                    dockId: "mixer"
                    title: qsTr("Audio Mixer")

                    AudioMixerPanel {
                        anchors.fill: parent
                        horizontal: dockLayout.horizontal.indexOf("mixer") >= 0
                        show: root.show
                        onFailed: message => operationErrorDialog.tell(message)
                    }
                }

                DockPanel {
                    area: dock
                    dockId: "timers"
                    title: qsTr("Timers")

                    TimersPanel {
                        anchors.fill: parent
                        session: root.session
                        onServiceTimersRequested: servicePanel.serviceSettings().openDialog("timers")
                        onGlobalTimersRequested: root.settings().openPage("timers")
                    }
                }
            }

            AppBar {
                Layout.fillWidth: true
                session: root.session
                libraryShow: root.libraryShow
                sync: root.sync
                layout: dockLayout
                onInteracted: root.blurFields()
                onLibrariesRequested: root.settings().openPage("library")
                onCollaborationRequested: root.collaboration().show()
                onSettingsRequested: root.settings().openDialog()
                onSyncRequested: root.settings().openPage("sync")
                onFontsRequested: root.settings().openPage("fonts")
                onUpdatesRequested: root.settings().openPage("tools")
            }
        }
    }

    // The windows the bar and the panels open are made the first time they
    // are asked for (LazyLoader). An output opened from Settings > Outputs, or
    // a song from Settings > Fonts, draws over Settings, and closing it goes
    // back there.
    function settings(): AppSettingsDialog {
        return appSettingsLoader.load() as AppSettingsDialog
    }
    function outputEditor(): OutputEditDialog {
        return outputEditorLoader.load() as OutputEditDialog
    }
    function settingsSongEditor(): SongEditDialog {
        return songEditorLoader.load() as SongEditDialog
    }
    function collaboration(): CollaborationWindow {
        return collaborationLoader.load() as CollaborationWindow
    }
    function saveAsFreeform(): SaveAsFreeformDialog {
        return saveAsFreeformLoader.load() as SaveAsFreeformDialog
    }

    /// A window opened over Settings has closed: Settings takes the keys
    /// again, and shows what that window changed.
    function backToSettings() {
        const shown = appSettingsLoader.item as AppSettingsDialog
        if (shown && shown.open) {
            shown.editorClosed()
            shown.forceActiveFocus()
        }
    }

    LazyLoader {
        id: appSettingsLoader
        objectName: "AppSettingsDialog"
        sourceComponent: AppSettingsDialog {
            session: root.session
            show: root.show
            remote: root.remote
            sync: root.sync
            onOutputSettingsRequested: (show, name) => root.outputEditor().openFor(show, name)
            onFailedClosed: message => operationErrorDialog.tell(message)
            onSongEditRequested: function (id, item) {
                if (item)
                    root.settingsSongEditor().openItem(id)
                else
                    root.settingsSongEditor().openLibrary(id)
            }
        }
    }

    LazyLoader {
        id: collaborationLoader
        objectName: "CollaborationWindow"
        sourceComponent: CollaborationWindow {
            sync: root.sync
            onFailed: message => operationErrorDialog.tell(message)
        }
    }

    LazyLoader {
        id: outputEditorLoader
        objectName: "OutputEditDialog"
        sourceComponent: OutputEditDialog {
            id: outputEditor
            session: root.session
            z: Style.sheetZ + 1
            onOpenChanged: {
                if (!outputEditor.open)
                    root.backToSettings()
            }
        }
    }

    LazyLoader {
        id: songEditorLoader
        objectName: "SongEditDialog"
        sourceComponent: SongEditDialog {
            id: songEditor
            session: root.session
            show: root.libraryShow
            z: Style.sheetZ + 1
            onOpenChanged: {
                if (!songEditor.open)
                    root.backToSettings()
            }
        }
    }

    // The slide editor opens itself when the session opens a document, so it
    // is made then.
    LazyLoader {
        id: slideEditorLoader
        objectName: "SlideEditorWindow"
        sourceComponent: SlideEditorWindow {
            session: root.session
            show: root.session.designedShow
        }
    }

    // Another show is shown: an output's number pressed was the other's, and
    // the Output window on a program's output closes, unsaved, as the program
    // has. (Settings' own pages of the show follow it.)
    Connections {
        target: root.session
        function onShownShowChanged() {
            root.disarmOutput()
            const editor = outputEditorLoader.item as OutputEditDialog
            if (editor && editor.open && editor.show !== root.libraryShow)
                editor.close()
        }
    }

    Connections {
        target: root.session ? root.session.slideEdit : null
        function onDocumentChanged() {
            if (root.session.slideEdit.active)
                slideEditorLoader.load()
        }
    }

    LazyLoader {
        id: saveAsFreeformLoader
        objectName: "SaveAsFreeformDialog"
        sourceComponent: SaveAsFreeformDialog {
            session: root.session
            onFailed: message => operationErrorDialog.tell(message)
        }
    }

    // A library that will not open leaves every action disabled. Say why, so it
    // does not read as "my songs are gone".
    AppDialog {
        id: unopenedDialog
        readonly property bool failed: !!root.session && !root.session.ready && !!root.session.databaseError
        onFailedChanged: unopenedDialog.open = unopenedDialog.failed
        // With the library list refused there is no library to name.
        title: root.session && !root.session.libraries.activeId
               ? qsTr("Could not read the library list") : qsTr("Could not open the library")
        acknowledge: true
        blurb: root.session ? root.session.databaseError : ""
    }

    // A command that failed with no way to say so in its own dialog (a save,
    // an import, a move). Shown here rather than only logged, so a failure
    // never reads as "nothing happened".
    AppDialog {
        id: operationErrorDialog
        property list<string> messages: []
        title: qsTr("That did not work")
        blurb: operationErrorDialog.messages.join("\n\n")
        acknowledge: true

        /// Show ``message`` under those not closed yet, unless it is one of
        /// them: what keeps failing says the same each time.
        function tell(message: string) {
            const shown = operationErrorDialog.open ? operationErrorDialog.messages : []
            if (!shown.includes(message))
                operationErrorDialog.messages = [...shown, message]
            operationErrorDialog.open = true
        }
    }

    Connections {
        target: root.session
        function onErrorOccurred(message) {
            operationErrorDialog.tell(message)
        }
    }

    // The open library and the other computers were apart too long to
    // combine their changes: what is here that they never had stays only in a
    // copy, if one is kept. It asks by itself only while nothing is live;
    // Settings › Sync asks too.
    AppDialog {
        id: apartDialog
        readonly property var syncState: root.sync && root.session
                                         ? (root.sync.libraryStates[root.session.libraries.activeId] || ({}))
                                         : ({})
        readonly property bool asking: !!apartDialog.syncState.askNow
        onAskingChanged: apartDialog.open = apartDialog.asking
        title: qsTr("Apart too long")
        blurb: qsTr("This computer and the others were apart too long to combine their changes. The library "
                    + "goes on as the others have it. Keep a copy of it as it is here first, as a library of "
                    + "its own?")
        acceptLabel: qsTr("Copy, then refresh")
        otherLabel: qsTr("Refresh")
        cancelLabel: qsTr("Not now")
        onAccepted: root.refreshApart(true)
        onOtherChosen: root.refreshApart(false)
    }

    function refreshApart(keepCopy: bool) {
        const err = root.sync.refreshLibrary(root.session.libraries.activeId, keepCopy)
        if (err.length)
            operationErrorDialog.tell(err)
    }

    Connections {
        target: root.sync
        function onFinished(action, result) {
            if (action === "refresh" && !result.ok)
                operationErrorDialog.tell(result.error)
        }
    }

    // The Windows installer or the macOS disk image is open, and replaces the
    // app only once it has quit: the window closes as it does when the user
    // closes it.
    Connections {
        target: root.session ? root.session.updates : null
        function onQuitForInstall() {
            root.close()
        }
    }

    // An output changed shape: what was laid out on it was carried over once,
    // and the operator adjusts what looks wrong.
    AppDialog {
        id: canvasFittedDialog
        title: qsTr("Fitted to the new canvas")
        acknowledge: true
    }

    Connections {
        target: root.show ? root.show.outputSettings : null
        function onCanvasFitted(message) {
            canvasFittedDialog.ask(message)
        }
    }
}
