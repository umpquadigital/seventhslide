import QtQuick
import SeventhSlide

// Picks a theme of one kind (song, Bible, media or background) for one output
// (song editor, service settings, Freeform fill), in a WindowShell: the theme
// gallery the Output window shows, led by its Inherit tiles, with Cancel /
// Select.
ModalWindow {
    id: root
    z: Style.pickerZ
    // Over the window it is picked for, and hidden with it.
    coverWindow: false

    /// The show whose outputs' themes it shows.
    required property ShowConsole show

    property string outputName: ""
    property string kind: "song" // one of show.themes.kinds
    property string selectedId: ""
    /// The tiles that lead the gallery for no theme of its own, each
    /// ``{id, label, icon, caption}`` (ThemeGalleryView.inheritTiles): what a
    /// pick of one hands back, the words or glyph in its frame and its name.
    property var inheritTiles: [{ id: "", label: qsTr("Inherit"), caption: qsTr("Inherit") }]
    property string titleText: ""
    property int galleryRevision: 0
    property var defaults: ({})

    signal accepted(string themeId)

    function openFor(output, themeKind, currentId) {
        root.outputName = String(output || "")
        root.kind = String(themeKind || "")
        root.selectedId = String(currentId || "")
        root.resetBrowse()
        root.defaults = (root.show && root.outputName.length)
                        ? (root.show.themes.categoryDefaults(root.outputName) || {})
                        : ({})
        root.galleryRevision += 1
        root.open = true
    }

    function close() {
        root.open = false
        root.resetBrowse()
    }

    /// The gallery's menus, when one is open.
    function dismissInner() {
        if (!gallery.menuOpen)
            return false
        gallery.closeMenus()
        return true
    }

    function resetBrowse() {
        gallery.reset()
        gallery.defaultsOnly = false
    }

    function confirm() {
        root.accepted(root.selectedId)
        root.close()
    }

    // ``themes.list`` is a method, so a binding that called it directly would
    // never re-run; naming the revisions here makes it track them.
    readonly property var themes: (
        (root.show ? root.show.themes.libraryRevision : 0),
        root.galleryRevision,
        ((root.show && root.outputName.length)
         ? (root.show.themes.list(root.outputName, root.kind) || [])
         : [])
    )

    readonly property string resolvedTitle: {
        if (root.titleText.length)
            return root.titleText
        switch (root.kind) {
        case "bg":
            return qsTr("Select Background Theme")
        case "bible":
            return qsTr("Select Bible Theme")
        case "media":
            return qsTr("Select Media Theme")
        default:
            return qsTr("Select Song Theme")
        }
    }

    WindowShell {
        id: box
        anchors.centerIn: parent
        width: Math.min(Style.pickerWindowW, parent.width - 40)
        height: Math.min(Style.pickerWindowH, parent.height - 40)
        title: root.resolvedTitle
        acceptLabel: qsTr("Select")
        onCanceled: root.cancel()
        onAccepted: root.confirm()

        // A click on the page's own surface lets go of the search and menus.
        MouseArea {
            anchors.fill: parent
            onClicked: {
                gallery.releaseSearch()
                gallery.closeMenus()
            }
        }

        ThemeGalleryView {
            id: gallery
            anchors.fill: parent
            show: root.show
            themes: root.themes
            defaults: root.defaults
            outputName: root.outputName
            kind: root.kind
            selectedId: root.selectedId
            inheritTiles: root.inheritTiles
            onPicked: function (themeId) { root.selectedId = themeId }
            onActivated: function (themeId) {
                root.selectedId = themeId
                root.confirm()
            }
            onSearchEscaped: root.close()
        }
    }
}
