import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Output editor: its pages in a WindowShell. A theme opened from its gallery
// is edited in the slide editor (SlideEditorWindow), which draws over this.
// OutputEditState is its view-model; this is the sheet around its panels,
// plus what only a view has: the confirm the state asks for, focus and keys.
// Closing with a change to General unsaved asks first; the other pages keep
// each change as it is made.
ModalWindow {
    id: root

    required property SessionFacade session
    /// The show whose output it edits, as it was opened.
    readonly property alias show: outputEditState.show

    open: outputEditState.open
    discardName: "outputDiscardConfirm"
    discardBlurb: qsTr("Closing the editor now loses what you have not saved.")

    OutputEditState {
        id: outputEditState
        session: root.session
        onConfirmWanted: function (title, acceptLabel, danger, question, act) {
            confirm.askThen(title, acceptLabel, danger, question, act)
        }
    }

    /// Close at once, unsaved.
    function close() {
        outputEditState.close()
    }

    function hasChanges() {
        return outputEditState.dirty
    }

    /// Take what is being typed on Destinations; false when it was refused or
    /// a passphrase is missing, which the footer says.
    function leaveDestinations() {
        if (outputEditState.tab !== "destinations")
            return true
        outputEditState.error.clear()
        destinationsTable.finishTyping()
        return !outputEditState.errorText.length
    }

    /// A gallery menu, when one is open, or a destination's field.
    function dismissInner() {
        if (!themeGallery.menuOpen)
            return !root.leaveDestinations()
        themeGallery.closeMenus()
        return true
    }

    /// Open on ``show``'s output ``name``, at tab ``startTab`` ("general" by
    /// default).
    function openFor(show, name, startTab) {
        outputEditState.openFor(show, name, startTab)
    }

    function clearFieldFocus() {
        modalClickAway.forceActiveFocus()
    }

    ConfirmDialog {
        id: confirm
    }

    WindowShell {
        id: modalBox
        width: Math.min(Style.outputWindowW, parent.width - 40)
        height: Math.min(Style.outputWindowH, parent.height - 40)
        title: qsTr("Output")
        // General, a gallery per theme library, then Destinations, which an
        // output previewed here only has none of. A text theme's library has
        // its content's icon (ContentTypes); Media's is the video one,
        // Backgrounds keeping the picture.
        readonly property var kindIcons: ({ song: ContentTypes.of("song").icon,
                                            bible: ContentTypes.of("bible").icon,
                                            media: "video", bg: "image" })
        pages: [{ id: "general", label: qsTr("General"), icon: "settings" }]
               .concat(outputEditState.themeKinds.map(function (k) {
                   return { id: k.kind, label: k.label, icon: modalBox.kindIcons[k.kind] }
               }))
               .concat(root.show && root.show.destinations.previewOnly
                       ? [] : [{ id: "destinations", label: qsTr("Destinations"), icon: "display" }])
        page: outputEditState.tab
        onPageActivated: function (id) {
            if (!root.leaveDestinations())
                return
            root.clearFieldFocus()
            outputEditState.switchTab(id)
        }
        closeOnly: outputEditState.tab !== "general"
        acceptEnabled: outputEditState.dirty
        saveKeyScope: root
        errorText: outputEditState.errorText
        onCanceled: root.cancel()
        onAccepted: outputEditState.saveGeneral()

        MouseArea {
            id: modalClickAway
            anchors.fill: parent
            focus: true
            onClicked: {
                themeGallery.closeMenus()
                root.clearFieldFocus()
            }

            // ========== BROWSE: General ==========
            OutputGeneralPanel {
                visible: outputEditState.tab === "general"
                dialog: outputEditState
            }

            // ========== BROWSE: Destinations ==========
            ColumnLayout {
                anchors.fill: parent
                visible: outputEditState.tab === "destinations"
                spacing: 14

                PageHeader {
                    title: qsTr("Destinations")
                    text: qsTr("Where this output’s picture goes: a monitor or projector, a window on "
                               + "the desktop, an NDI® source on the network, an SRT stream, a Blackmagic "
                               + "card or a virtual camera.")
                }

                DestinationsTable {
                    id: destinationsTable
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    dialog: outputEditState.destState
                }
            }

            // ========== BROWSE: Theme gallery (each theme library) ==========
            OutputThemeGallery {
                id: themeGallery
                anchors.fill: parent
                visible: outputEditState.onThemeTab
                dialog: outputEditState
                focusSink: modalClickAway
            }
        }
    }

    Keys.onPressed: function (event) {
        if (outputEditState.onThemeTab
                && outputEditState.selectedId
                && !themeGallery.searchFocused
                && (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace)) {
            outputEditState.deleteSelected()
            event.accepted = true
        }
    }
}
