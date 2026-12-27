import QtQuick
import SeventhSlide

// A video: when it plays, and what shows until it does
SidebarSection {
    id: sec
    visible: sec.side.has && sec.side.type === "video"
    sectionId: "video"
    title: qsTr("Video")
    SidebarRow {
        label: sec.side.sel.filename ? sec.dialog.mediaName(true, sec.side.sel.filename) : qsTr("No video")
        AppButton {
            objectName: "sideVideoChange"
            size: "compact"
            label: qsTr("Change…")
            onClicked: sec.dialog.mediaFileAsked("video_file")
        }
    }
    SidebarChoiceRow {
        label: qsTr("Fit")
        controlName: "sideVideoFit"
        dialog: sec.dialog
        prop: "object_fit"
        options: sec.side.fits
    }
    SidebarChoiceRow {
        label: qsTr("Start")
        controlName: "sideVideoStart"
        dialog: sec.dialog
        prop: "video_start"
        options: [
            { value: "on_show", label: qsTr("On show") },
            { value: "on_click", label: qsTr("On click") }
        ]
    }
    SidebarToggleRow {
        label: qsTr("Loop")
        controlName: "sideVideoLoop"
        dialog: sec.dialog
        prop: "video_loop"
    }
    SidebarToggleRow {
        label: qsTr("Mute")
        controlName: "sideVideoMute"
        dialog: sec.dialog
        prop: "video_mute"
    }
    // Shown until it plays: on a click's wait, and in thumbnails.
    SidebarRow {
        label: sec.side.sel.video_poster ? sec.dialog.mediaName(false, sec.side.sel.video_poster)
                                     : qsTr("No poster")
        AppButton {
            objectName: "sideVideoPoster"
            size: "compact"
            label: qsTr("Choose…")
            onClicked: sec.dialog.mediaFileAsked("poster")
        }
        AppButton {
            visible: String(sec.side.sel.video_poster || "").length > 0
            size: "compact"
            ghost: true
            label: qsTr("Clear")
            onClicked: sec.dialog.setProp("video_poster", "")
        }
    }
}
