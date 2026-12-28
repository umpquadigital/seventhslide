pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "js/ListKeys.js" as ListKeys
import "js/SectionKeys.js" as SectionKeys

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
    readonly property ShowConsole show: root.session.shownShow
    /// The library show. Global Blank and Freeze and the Live switch are its,
    /// whatever show is shown; so are the songs the dialogs edit.
    readonly property ShowConsole libraryShow: root.session.libraryShow

    /// Something else was worked: the library's search and the controller's
    /// address bar give up the keys, so the operator's shortcuts work again.
    function blurFields() {
        libraryPanel.clearFieldFocus()
        controller.clearFieldFocus()
    }

    /// The Controller was worked, or the window's own space pressed: a library
    /// tab or the rundown gives up the list keys, so Return there sends nothing
    /// again.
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
    component OperatorKey: Shortcut {
        enabled: !Modals.open
    }

    Component.onCompleted: Modals.overLive = true

    OperatorKey {
        sequences: ["Right", "Down", "PgDown"]
        onActivated: controller.navigateNext()
    }
    OperatorKey {
        sequences: ["Left", "Up", "PgUp"]
        onActivated: controller.navigatePrev()
    }
    // Play or pause, once however long it is held.
    OperatorKey {
        sequence: "Space"
        autoRepeat: false
        onActivated: controller.toggleMedia()
    }
    // Transition: what is cued on the focused stack goes live, and what was
    // live goes back to its Preview, by its theme's transition.
    OperatorKey {
        sequence: "T"
        onActivated: controller.take()
    }

    // Alt with a letter goes to a section, and with Left or Right to the one
    // before or after. In a field they type: Option makes letters on macOS.
    component SectionKey: Shortcut {
        enabled: !Modals.open && !(root.activeFocusItem instanceof TextInput)
        autoRepeat: false
    }
    Instantiator {
        model: SectionKeys.keys
        delegate: SectionKey {
            id: sectionKey
            required property string modelData
            sequence: sectionKey.modelData
            onActivated: controller.jumpToSection(SectionKeys.sections[sectionKey.modelData])
        }
    }
    SectionKey {
        sequence: "Alt+Right"
        onActivated: controller.nextSection()
    }
    SectionKey {
        sequence: "Alt+Left"
        onActivated: controller.prevSection()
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
        delegate: OperatorKey {
            id: digitKey
            required property int index
            sequence: String(digitKey.index + 1)
            onActivated: root.armOutput(digitKey.index)
        }
    }
    OperatorKey {
        sequence: "B"
        onActivated: root.blankOrFreeze(false)
    }
    OperatorKey {
        sequence: "F"
        onActivated: root.blankOrFreeze(true)
    }
    OperatorKey {
        sequence: "Shift+B"
        onActivated: {
            root.disarmOutput()
            controller.toggleStackBlank()
        }
    }
    OperatorKey {
        sequence: "Shift+F"
        onActivated: {
            root.disarmOutput()
            controller.toggleStackFreeze()
        }
    }
    // The system's own key for an app's settings: Command+, on macOS, where
    // people expect it; none on Windows, where there is no such key.
    Shortcut {
        sequences: [StandardKey.Preferences]
        enabled: !Modals.open && root.session.ready
        onActivated: root.settings().openDialog()
    }
    OperatorKey {
        sequence: "Shift+Esc"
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
                    id: serviceDock
                    area: dock
                    dockId: "service"
                    title: qsTr("Service")

                    ServicePanel {
                        id: servicePanel
                        anchors.fill: parent
                        session: root.session
                        show: root.show
                        controllerColumn: controller
                        dock: serviceDock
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
                        onSaveAsFreeformRequested: (name, save) => root.saveAsFreeform().askFor(name, save)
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
                        onOutputSettingsRequested: id => root.outputEditor().openFor(root.show, id)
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
                onSettingsRequested: page => root.settings().openPage(page)
                onCollaborationRequested: root.collaboration().show()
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
            onOutputSettingsRequested: (show, id) => root.outputEditor().openFor(show, id)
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

    Connections {
        target: root.session
        // Another show is shown: an output's number pressed was the other's, and
        // the Output window on a program's output closes, unsaved, as the program
        // has. (Settings' own pages of the show follow it.)
        function onShownShowChanged() {
            root.disarmOutput()
            const editor = outputEditorLoader.item as OutputEditDialog
            if (editor && editor.open && editor.show !== root.libraryShow)
                editor.close()
        }
        function onErrorOccurred(message) {
            operationErrorDialog.tell(message)
        }
    }

    Connections {
        target: root.session.slideEdit
        function onDocumentChanged() {
            if (root.session.slideEdit.active)
                slideEditorLoader.load()
        }
    }

    LazyLoader {
        id: saveAsFreeformLoader
        objectName: "SaveAsFreeformDialog"
        sourceComponent: SaveAsFreeformDialog {
            onFailed: message => operationErrorDialog.tell(message)
        }
    }

    // A library that will not open leaves every action disabled. Say why, so it
    // does not read as "my songs are gone".
    AppDialog {
        id: unopenedDialog
        readonly property bool failed: !root.session.ready && !!root.session.databaseError
        onFailedChanged: unopenedDialog.open = unopenedDialog.failed
        // With the library list refused there is no library to name.
        title: !root.session.libraries.activeId
               ? qsTr("Could not read the library list") : qsTr("Could not open the library")
        acknowledge: true
        blurb: root.session.databaseError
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

    // Said once on this computer of each library an earlier version shared;
    // its line and Settings › Sync go on saying it.
    AppDialog {
        id: shareAgainDialog
        objectName: "shareAgainDialog"
        readonly property list<string> names: root.sync ? root.sync.notTold : []
        readonly property bool due: shareAgainDialog.names.length > 0
        onDueChanged: if (shareAgainDialog.due) shareAgainDialog.open = true
        title: qsTr("Shared libraries have to be shared again")
        blurb: qsTr("This version of SeventhSlide syncs in a new way. Everything in %1 is still here, but it no "
                    + "longer syncs.\n\nOn one computer, the one you use most to prepare services, open "
                    + "Settings › Sync and put it online again. Then invite the other computers.")
               .arg(shareAgainDialog.names.map(name => qsTr("“%1”").arg(name)).join(", "))
        acknowledge: true
        onClosed: root.sync.told()
    }

    // The open library and the other computers were apart too long to
    // combine their changes: what is here that they never had stays only in a
    // copy, if one is kept. It asks by itself only while nothing is live;
    // Settings › Sync asks too.
    AppDialog {
        id: apartDialog
        readonly property bool asking:
            !!root.sync?.libraryStates[root.session.libraries.activeId]?.askNow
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
        target: root.session.updates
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
        target: root.show.outputSettings
        function onCanvasFitted(message) {
            canvasFittedDialog.ask(message)
        }
    }
}
