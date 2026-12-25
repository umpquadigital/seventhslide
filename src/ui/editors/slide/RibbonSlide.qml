pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The Slide tab: New slide, Duplicate and Delete slide, and the slide's
// background (Freeform); a song theme's title slides; a background theme's
// fill, and whether Blank hides it.
Row {
    id: tab
    required property SlideEditState dialog
    /// The theme's background: "transparent", "color", "image" or "video".
    readonly property string bgType: String(tab.dialog.setting("background_type"))
    readonly property bool bgVideo: tab.bgType === "video"
    readonly property ShowConsole show: tab.dialog.show
    readonly property var bg: tab.dialog.edit ? tab.dialog.edit.slides.background : ({})
    readonly property bool assetCopying: !!(tab.show && tab.show.themes.copyingAsset)
    readonly property int assetCopyPercent: tab.show
        ? Math.round(tab.show.themes.assetCopyProgress * 100) : 0
    height: parent ? parent.height : implicitHeight

    // A colour background just picked opens its picker under its swatch.
    Connections {
        target: tab.dialog
        function onSlideBgColorAsked() { Qt.callLater(slideBgSwatch.openPicker) }
    }

    // ---- a Freeform slide
    RibbonGroup {
        first: true
        visible: tab.dialog.isFreeform
        height: parent.height
        row1: [
            RibbonButton {
                objectName: "ribbonNewSlide"
                icon: "newSlide"
                label: qsTr("New slide")
                onClicked: { tab.dialog.closeEdits(); tab.dialog.report(tab.dialog.edit.slides.insert()) }
            }
        ]
        row2: [
            RibbonButton {
                objectName: "ribbonDuplicateSlide"
                icon: "copy"
                label: qsTr("Duplicate")
                onClicked: { tab.dialog.closeEdits(); tab.dialog.report(tab.dialog.edit.slides.duplicate()) }
            },
            RibbonButton {
                objectName: "ribbonDeleteSlide"
                icon: "trash"
                hint: qsTr("Delete slide")
                enabled: tab.dialog.edit.slides.count > 1
                onClicked: { tab.dialog.closeEdits(); tab.dialog.report(tab.dialog.edit.slides.remove()) }
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isFreeform
        height: parent.height
        row1: [
            RibbonDropdown {
                objectName: "ribbonBackgroundKind"
                label: qsTr("Background")
                fieldWidth: 110
                // The slide's own background: a background theme is copied
                // in with From theme, never linked.
                options: [
                    { value: "none", label: qsTr("None") },
                    { value: "color", label: qsTr("Color") },
                    { value: "image", label: qsTr("Picture") },
                    { value: "video", label: qsTr("Video") }
                ]
                value: String(tab.bg.kind)
                onPicked: function (v) { tab.dialog.applySlideBgKind(v) }
            },
            RibbonSwatch {
                id: slideBgSwatch
                objectName: "ribbonBackgroundColor"
                visible: tab.bg.kind === "color"
                value: String(tab.bg.color || "")
                dialogTitle: qsTr("Slide background color")
                onEdited: function (v) { tab.dialog.report(tab.dialog.edit.slides.setBackground("color", v)) }
            }
        ]
        row2: [
            RibbonButton {
                objectName: "ribbonBackgroundTheme"
                icon: "themes"
                label: qsTr("From theme…")
                onClicked: tab.dialog.slideThemeAsked()
            },
            RibbonButton {
                objectName: "ribbonBackgroundPicture"
                visible: tab.bg.kind === "image"
                icon: "image"
                label: qsTr("Picture…")
                onClicked: tab.dialog.slideBgImageAsked()
            },
            RibbonButton {
                objectName: "ribbonBackgroundVideo"
                visible: tab.bg.kind === "video"
                icon: "video"
                label: qsTr("Video…")
                onClicked: tab.dialog.slideBgVideoAsked()
            }
        ]
    }
    // ---- a text theme: a song's title slides, in the song's contexts
    RibbonGroup {
        first: true
        visible: tab.dialog.songContext
        height: parent.height
        row1: [
            RibbonButton {
                objectName: "ribbonTitleSlides"
                icon: "titles"
                label: qsTr("Title slides")
                on: !!tab.dialog.setting("show_title_slides")
                onClicked: tab.dialog.setSetting("show_title_slides", !tab.dialog.setting("show_title_slides"))
            }
        ]
        row2: [
            RibbonButton {
                objectName: "ribbonTitleShowsLines"
                icon: "captions"
                label: qsTr("Title shows lines")
                enabled: !!tab.dialog.setting("show_title_slides")
                on: !!tab.dialog.setting("title_slide_show_lines")
                onClicked: tab.dialog.setSetting("title_slide_show_lines", !tab.dialog.setting("title_slide_show_lines"))
            }
        ]
    }

    // ---- a background theme
    RibbonGroup {
        first: true
        visible: tab.dialog.mode === "bg"
        height: parent.height
        row1: [
            RibbonDropdown {
                objectName: "ribbonBgType"
                label: qsTr("Fill")
                fieldWidth: 120
                options: [
                    { value: "transparent", label: qsTr("Transparent") },
                    { value: "color", label: qsTr("Color") },
                    { value: "image", label: qsTr("Picture") },
                    { value: "video", label: qsTr("Video") }
                ]
                value: tab.bgType
                onPicked: function (v) { tab.dialog.setSetting("background_type", v) }
            },
            RibbonSwatch {
                objectName: "ribbonBgColor"
                visible: tab.bgType === "color"
                value: String(tab.dialog.setting("background_color") || "")
                dialogTitle: qsTr("Background color")
                onEdited: function (v) { tab.dialog.setSetting("background_color", v) }
            }
        ]
        row2: [
            RibbonButton {
                objectName: "ribbonBgChoose"
                visible: tab.bgType === "image" || tab.bgVideo
                icon: tab.bgVideo ? "video" : "image"
                label: tab.assetCopying ? qsTr("Copying… %1%").arg(tab.assetCopyPercent) : qsTr("Choose…")
                enabled: !tab.assetCopying
                onClicked: tab.dialog.assetAsked(tab.bgVideo ? "bg_video" : "bg", tab.bgVideo)
            },
            RibbonButton {
                objectName: "ribbonBgClear"
                visible: tab.bgType === "image" || tab.bgVideo
                icon: "close"
                label: qsTr("Clear")
                enabled: String(tab.dialog.setting(tab.bgVideo ? "background_video" : "background_image") || "").length > 0
                onClicked: tab.dialog.report(tab.dialog.edit.theme.clearAsset(tab.bgVideo ? "bg_video" : "bg"))
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.mode === "bg"
        height: parent.height
        row1: [
            RibbonButton {
                objectName: "ribbonBgBlanks"
                icon: "blank"
                label: qsTr("Blank hides this")
                on: !!tab.dialog.setting("background_blanks")
                onClicked: tab.dialog.setSetting("background_blanks", !tab.dialog.setting("background_blanks"))
            }
        ]
    }
}
