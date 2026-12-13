import QtQuick
import SeventhSlide

// A video: when it plays, and what shows until it does
SidebarSection {
    id: sec
    required property var side // SlideSidebar
    visible: sec.side.has && sec.side.type === "video"
    dialog: sec.side.dialog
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
    SidebarRow {
        label: qsTr("Fit")
        SidebarChoice {
            objectName: "sideVideoFit"
            dialog: sec.dialog
            prop: "object_fit"
            options: sec.side.fits
        }
    }
    SidebarRow {
        label: qsTr("Start")
        SidebarChoice {
            objectName: "sideVideoStart"
            dialog: sec.dialog
            prop: "video_start"
            options: [
                { value: "on_show", label: qsTr("On show") },
                { value: "on_click", label: qsTr("On click") }
            ]
        }
    }
    SidebarRow {
        label: qsTr("Loop")
        SidebarToggle {
            objectName: "sideVideoLoop"
            dialog: sec.dialog
            prop: "video_loop"
        }
    }
    SidebarRow {
        label: qsTr("Mute")
        SidebarToggle {
            objectName: "sideVideoMute"
            dialog: sec.dialog
            prop: "video_mute"
        }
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
            objectName: "sideVideoPosterClear"
            visible: String(sec.side.sel.video_poster || "").length > 0
            size: "compact"
            ghost: true
            label: qsTr("Clear")
            onClicked: sec.side.setProp("video_poster", "")
        }
    }
}
