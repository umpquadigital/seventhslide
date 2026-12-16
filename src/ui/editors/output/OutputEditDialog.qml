pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Dialogs
import SeventhSlide

// Output editor: its pages in a WindowShell. A theme opened from its gallery
// is edited in the slide editor (SlideEditorWindow), which draws over this.
// OutputEditState is its view-model; this is the sheet around its panels,
// plus what only a view has: the confirms the state asks for, focus and keys.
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
        onThemeDeleteAsked: function (message) { themeDeleteConfirm.ask(message) }
    }

    /// Close at once, unsaved.
    function close() {
        outputEditState.close()
    }

    function hasChanges() {
        return outputEditState.hasChanges()
    }

    /// A gallery menu, when one is open.
    function dismissInner() {
        if (!themeGallery.anyMenuOpen)
            return false
        outputEditState.closeGalleryMenus()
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

    AppDialog {
        id: themeDeleteConfirm
        title: qsTr("Delete theme")
        acceptLabel: qsTr("Delete")
        danger: true
        onAccepted: outputEditState.confirmDeleteTheme()
    }

    AppDialog {
        id: destinationRemoveConfirm
        objectName: "destinationRemoveConfirm"
        /// The destination it asks about.
        property string destId: ""
        title: qsTr("Remove destination")
        acceptLabel: qsTr("Remove")
        danger: true
        onAccepted: outputEditState.destState.removeDestination(destinationRemoveConfirm.destId)
    }
    Connections {
        target: outputEditState.destState
        function onRemoveAsked(id, message) {
            destinationRemoveConfirm.destId = id
            destinationRemoveConfirm.ask(message)
        }
    }

    WindowShell {
        id: modalBox
        anchors.centerIn: parent
        width: Math.min(Style.outputWindowW, parent.width - 40)
        height: Math.min(Style.outputWindowH, parent.height - 40)
        color: Style.panelBg
        title: qsTr("Output")
        // General, a gallery per theme library, then Destinations, which an
        // output previewed here only has none of. A text theme's library has
        // its content's icon (ContentTypes); Media's is the video one,
        // Backgrounds keeping the picture.
        readonly property var kindIcons: ({ song: "song", bible: "bible", media: "video", bg: "image" })
        pages: [{ id: "general", label: qsTr("General"), icon: "settings" }]
               .concat(outputEditState.themeKinds.map(function (k) {
                   return { id: k.kind, label: k.label, icon: modalBox.kindIcons[k.kind] }
               }))
               .concat(root.show && root.show.destinations.previewOnly
                       ? [] : [{ id: "destinations", label: qsTr("Destinations"), icon: "display" }])
        page: outputEditState.tab
        onPageActivated: function (id) {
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
                outputEditState.closeGalleryMenus()
                root.clearFieldFocus()
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // Body: the window's page area; a ScrollPage runs to the
                // window's edges.
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    // ========== BROWSE: General ==========
                    OutputGeneralPanel {
                        id: outGeneralFlick
                        anchors.fill: parent
                        visible: outputEditState.tab === "general"
                        dialog: outputEditState
                    }

                    // ========== BROWSE: Destinations ==========
                    OutputDestinationsPanel {
                        anchors.fill: parent
                        visible: outputEditState.tab === "destinations"
                        dialog: outputEditState.destState
                    }

                    // ========== BROWSE: Theme gallery (each theme library) ==========
                    OutputThemeGallery {
                        id: themeGallery
                        anchors.fill: parent
                        visible: outputEditState.onThemeTab
                        dialog: outputEditState
                        focusSink: modalClickAway
                    }

                } // Body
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
