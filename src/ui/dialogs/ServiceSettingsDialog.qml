pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import SeventhSlide

// A service's settings, in a WindowShell: its title, date, time and tags
// (General), its theme and audio fades on each screen (Themes), and the
// service saved as a package or as images (Export). The service toolbar opens
// it on the open service, the Services window on the one picked there.
// Nothing is kept until Save; an export runs when it is asked for.
Item {
    id: root
    visible: open
    // Over the Services window, which opens it on the service picked there.
    z: Style.sheetZ + 1
    focus: open

    required property SessionFacade session
    /// The library show: services open in it, and are themed for its outputs.
    readonly property ShowConsole libraryShow: root.session ? root.session.libraryShow : null

    property bool open: false
    property string errorText: ""
    property string tab: "general" // general | themes | export
    property var serviceId: -1
    property alias themeMap: themeMapEditor.themeMap
    /// The theme map as it was opened, to tell whether it changed.
    property string loadedThemeMap: ""

    /// The window closed, saved or not.
    signal closed()

    onTabChanged: {
        if (themePicker.open)
            themePicker.close()
        audioDialog.close()
    }

    /// The open service's settings, on General (the service toolbar's gear),
    /// or on page ``page`` ("themes", "export").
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
        root.serviceId = which
        general.load(details)
        root.themeMap = root.session.library.getServiceThemeMap(which)
        root.loadedThemeMap = JSON.stringify(root.themeMap)
        audio.load(details.audioFades)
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
        const was = root.open
        root.open = false
        root.errorText = ""
        root.themeMap = {}
        root.serviceId = -1
        if (was)
            root.closed()
    }

    /// Whether closing now would lose anything.
    function hasChanges() {
        return root.open && (general.hasChanges() || audio.hasChanges()
                             || JSON.stringify(root.themeMap) !== root.loadedThemeMap)
    }

    /// Close as the operator asks for it: unsaved changes are not lost unasked.
    function requestCancel() {
        if (themePicker.open)
            themePicker.close()
        audioDialog.close()
        if (root.hasChanges())
            discardConfirm.open = true
        else
            root.close()
    }

    /// Keep every change, in one step: a refusal keeps none of them.
    function save() {
        if (!root.session || root.serviceId < 0)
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
        const err = root.session.library.updateService(root.serviceId, change)
        if (err.length) {
            root.errorText = err
            return
        }
        root.close()
    }

    /// General's drafts: the title, date, time and tags, kept on Save.
    ServiceGeneralState {
        id: general
    }

    /// Themes' audio fades, each output's, kept on Save.
    ServiceAudioState {
        id: audio
    }

    /// Export's choices; it exports with the themes this window holds, and
    /// tells how an export ended here, the window open or not.
    ServiceExportState {
        id: exportState
        session: root.session
        serviceId: root.serviceId
        themeMap: root.themeMap
        serviceName: general.draftName.trim() || general.saved.name || ""
        onFailureAsked: text => exportError.ask(text)
        onNotesAsked: text => exportNotes.ask(text)
    }

    parent: Window.window ? Window.window.contentItem : parent
    width: visible && parent ? parent.width : 0
    height: visible && parent ? parent.height : 0

    ModalScrim {
        anchors.fill: parent
        tint: Style.sheetScrim
        onClicked: {
            if (themePicker.open)
                themePicker.close()
            else
                root.requestCancel()
        }
    }

    WindowShell {
        id: modalBox
        anchors.centerIn: parent
        width: Math.min(Style.settingsWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Service Settings")
        pages: [
            { id: "general", label: qsTr("General"), icon: "settings" },
            { id: "themes", label: qsTr("Themes"), icon: "image" },
            { id: "export", label: qsTr("Export"), icon: "export" }
        ]
        page: root.tab
        onPageActivated: function (id) { root.tab = id }
        errorText: root.errorText
        onCanceled: root.requestCancel()
        onAccepted: root.save()

        ServiceGeneralPage {
            id: generalPage
            anchors.fill: parent
            visible: root.tab === "general"
            dialog: general
        }

        // Themes and Export are made the first time they show, and kept.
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

                Text {
                    visible: themeOutRepeater.count === 0
                    width: themesPage.columnWidth
                    topPadding: 14
                    text: qsTr("No outputs yet.")
                    color: Style.textCaption
                    font.pixelSize: Style.fontBody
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
                           caption: qsTr("Output Default"), label: "", previous: false }]
    }

    Keys.onEscapePressed: function (event) {
        if (themePicker.open) {
            themePicker.close()
            event.accepted = true
            return
        }
        root.requestCancel()
        event.accepted = true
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

    DiscardConfirm {
        id: discardConfirm
        objectName: "serviceDiscardConfirm"
        onOpenChanged: if (!open && root.open) root.forceActiveFocus()
        blurb: qsTr("Closing the window now loses what you have not saved.")
        onAccepted: root.close()
    }
}
