import QtQuick
import SeventhSlide

// A theme's live source: what shows once its signal is lost
SidebarSection {
    id: sec
    visible: sec.dialog.themeContext === "live" && sec.dialog.selBinding === "video_area"
    sectionId: "live"
    title: qsTr("Live source")
    SidebarRow {
        label: qsTr("Signal lost")
        SidebarChoice {
            objectName: "sideLiveSignalLoss"
            dialog: sec.dialog
            from: "setting"
            prop: "live_signal_loss"
            fieldWidth: 160
            options: [
                { value: "hold", label: qsTr("Hold the last picture") },
                { value: "clear", label: qsTr("Show clear") }
            ]
        }
    }
}
