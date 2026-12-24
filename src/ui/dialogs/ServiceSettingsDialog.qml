pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A service's settings, in a WindowShell: its title, date, time and tags
// (General), its theme and audio fades on each screen (Themes), its own
// timers (Timers), and the service saved as a package or as images (Export).
// The service toolbar opens it on the open service, the Services window on the
// one picked there. Nothing is kept until Save; an export runs when it is
// asked for.
ModalWindow {
    id: root
    // Over the Services window, which opens it on the service picked there.
    z: Style.sheetZ + 1
    discardName: "serviceDiscardConfirm"

    required property SessionFacade session
    /// The library show: services open in it, and are themed for its outputs.
    readonly property ShowConsole libraryShow: root.session ? root.session.libraryShow : null

    property string errorText: ""
    property string tab: "general" // general | themes | timers | export
    /// The service open, by its uid: a sync may change its id meanwhile.
    property string serviceUid: ""
    property alias themeMap: themeMapEditor.themeMap
    /// The theme map as it was opened, to tell whether it changed.
    property string loadedThemeMap: ""

    onTabChanged: {
        if (themePicker.open)
            themePicker.close()
        audioDialog.close()
    }

    /// The open service's settings, on General (the service toolbar's ⋯ menu),
    /// or on page ``page`` ("themes", "timers", "export").
    function openDialog(page) {
        if (!root.session)
            return
        root.openFor(root.libraryShow.rundown.serviceId, false)
        if (page && root.open)
            root.tab = page
    }

    /// Service ``which``'s settings, on General; ``focusTitle`` puts the
    /// cursor in its title (a service just made, to be named).
    function openFor(which, focusTitle) {
        if (!root.session || which < 0)
            return
        const details = root.session.library.serviceDetails(which)
        if (details.name === undefined)
            return
        root.serviceUid = details.uid
        general.load(details)
        root.themeMap = root.session.library.getServiceThemeMap(which)
        root.loadedThemeMap = JSON.stringify(root.themeMap)
        audio.load(details.audioFades)
        ownTimers.load(which)
        root.errorText = ""
        root.tab = "general"
        root.open = true
        root.forceActiveFocus()
        if (focusTitle)
            Qt.callLater(generalPage.focusTitle)
    }

    function close() {
        if (themePicker.open)
            themePicker.close()
        audioDialog.close()
        root.open = false
        root.themeMap = {}
        root.serviceUid = ""
    }

    /// A timer's name being typed is dropped, and the theme picker closed when
    /// it is up.
    function dismissInner() {
        const timersShown = timersPage.item as TimerTable
        if (timersShown)
            timersShown.endEdit(false, "")
        if (!themePicker.open)
            return false
        themePicker.close()
        return true
    }

    function hasChanges() {
        return root.open && (general.hasChanges() || audio.hasChanges() || ownTimers.hasChanges()
                             || JSON.stringify(root.themeMap) !== root.loadedThemeMap)
    }

    /// Keep every change, in one step: a refusal keeps none of them.
    function save() {
        if (!root.session || !root.serviceUid.length)
            return
        const change = general.change()
        if (change.error !== undefined) {
            root.tab = "general"
            root.errorText = change.error
            return
        }
        if (JSON.stringify(root.themeMap) !== root.loadedThemeMap)
            change.themeMap = root.themeMap
        if (audio.hasChanges())
            change.audioFades = audio.fadesSet()
        if (ownTimers.hasChanges())
            change.timers = ownTimers.change()
        const library = root.session.library
        const err = library.updateService(library.serviceIdFor(root.serviceUid), change)
        if (err.length) {
            root.errorText = err
            return
        }
        root.close()
    }

    /// General's drafts: the title, date, time and tags, kept on Save.
    ServiceGeneralState {
        id: general
        session: root.session
    }

    /// Themes' audio fades, each output's, kept on Save.
    ServiceAudioState {
        id: audio
    }

    /// The service's own timers, kept on Save.
    ServiceTimersState {
        id: ownTimers
        session: root.session
    }

    /// Export's choices; it exports with the themes this window holds, and
    /// tells how an export ended here, the window open or not.
    ServiceExportState {
        id: exportState
        session: root.session
        serviceUid: root.serviceUid
        themeMap: root.themeMap
        serviceName: general.draftName.trim() || general.saved.name || ""
        onFailureAsked: text => exportError.ask(text)
        onNotesAsked: text => exportNotes.ask(text)
    }

    WindowShell {
        anchors.centerIn: parent
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Service Settings")
        pages: [
            { id: "general", label: qsTr("General"), icon: "settings" },
            { id: "themes", label: qsTr("Themes"), icon: "image" },
            { id: "timers", label: qsTr("Timers"), icon: "timer" },
            { id: "export", label: qsTr("Export"), icon: "export" }
        ]
        page: root.tab
        onPageActivated: function (id) { root.tab = id }
        errorText: root.errorText
        onCanceled: root.cancel()
        onAccepting: root.errorText = ""
        // Not while what was being typed will not do, or is asked about.
        onAccepted: if (!root.errorText.length && !timerConfirm.open) root.save()

        ServiceGeneralPage {
            id: generalPage
            anchors.fill: parent
            visible: root.tab === "general"
            dialog: general
        }

        // The other pages are made the first time they show, and kept.
        LazyPage {
            objectName: "serviceThemesPage"
            shown: root.tab === "themes"
            sourceComponent: ScrollPage {
                id: themesPage
                anchors.fill: parent

                PageHeader {
                    width: themesPage.columnWidth
                    title: qsTr("Themes")
                    text: qsTr("Choose how this service looks and how its audio fades on "
                               + "each screen. Anything left on Output Default keeps the "
                               + "screen’s own.")
                }

                EmptyListNote {
                    visible: themeOutRepeater.count === 0
                    width: themesPage.columnWidth
                    title: qsTr("No outputs yet")
                    hint: qsTr("Add one in Settings › Outputs.")
                }

                // One block per screen: its icon and name, then a text theme and a
                // background for songs and for Bible, and a text theme for media
                // with the audio fades beside it.
                Repeater {
                    id: themeOutRepeater
                    model: root.libraryShow ? root.libraryShow.outputs : null
                    delegate: Item {
                        id: screen
                        required property string outputId
                        required property string name
                        required property string icon
                        width: themesPage.columnWidth
                        height: block.height + 14

                        ScreenThemeSlots {
                            id: block
                            y: 14
                            width: parent.width
                            map: themeMapEditor
                            outputId: screen.outputId
                            outputName: screen.name
                            outputIcon: screen.icon
                            beside: ServiceAudioSlot {
                                fades: audio
                                audioDialog: audioDialog
                                outputId: screen.outputId
                                outputName: screen.name
                            }
                        }
                    }
                }
            }
        }

        LazyPage {
            id: timersPage
            objectName: "serviceTimersPage"
            shown: root.tab === "timers"
            sourceComponent: TimerTable {
                anchors.fill: parent
                timers: ownTimers.timers
                rows: ownTimers.draft
                ofService: true
                blurb: qsTr("Timers for this service only, such as each segment’s length. A clock on an output or "
                            + "a slide shows one by its name.")
                onAdded: function (fields) { ownTimers.add(fields) }
                onChanged: function (fields) { ownTimers.put(fields) }
                onRemoved: function (uid) { ownTimers.remove(uid) }
                onMoved: function (uid, step) { ownTimers.move(uid, step) }
                onReported: function (error) { root.errorText = error }
                onConfirmWanted: function (deleting, question, act) {
                    timerConfirm.askThen(deleting, question, act)
                }
            }
        }

        LazyPage {
            objectName: "serviceExportPage"
            shown: root.tab === "export"
            sourceComponent: ServiceExportPage {
                anchors.fill: parent
                dialog: exportState
            }
        }
    }

    ThemePickerDialog {
        id: themePicker
        show: root.libraryShow
    }

    ServiceAudioDialog {
        id: audioDialog
        objectName: "serviceAudioDialog"
        fades: audio
        onOpenChanged: if (!open && root.open) root.forceActiveFocus()
    }

    ThemeMapEditor {
        id: themeMapEditor
        show: root.libraryShow
        picker: themePicker
        scope: "service"
        inheritChoices: [{ id: "", slotName: qsTr("Output Default"),
                           caption: qsTr("Output Default"), label: "", previous: false,
                           outputDefault: true }]
    }

    TimerConfirm {
        id: timerConfirm
    }

    // How an export ended, over the main window if this one has closed.
    AppDialog {
        id: exportError
        objectName: "serviceExportError"
        title: qsTr("Could not export")
        acknowledge: true
    }
    AppDialog {
        id: exportNotes
        objectName: "serviceExportNotes"
        title: qsTr("Exported")
        acknowledge: true
    }
}
