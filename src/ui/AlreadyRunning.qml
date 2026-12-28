import QtQuick
import SeventhSlide

// What a second copy of SeventhSlide shows while another has its data folder
// (already_running.cpp, which goes on by itself once that one has gone). It
// has no session to read. Closing it is the answer: not to open, unless
// ``openAnyway`` is set by then.
Window {
    id: root
    property bool openAnyway: false
    readonly property real fullHeight: column.implicitHeight + 2 * Style.modalPad

    width: Style.modalWidth
    minimumWidth: Style.modalWidth
    maximumWidth: Style.modalWidth
    height: root.fullHeight
    minimumHeight: root.fullHeight
    maximumHeight: root.fullHeight
    visible: true
    title: qsTr("SeventhSlide")
    color: Style.dialogBg

    Column {
        id: column
        x: Style.modalPad
        y: Style.modalPad
        width: root.width - 2 * Style.modalPad
        spacing: Style.modalPad

        Column {
            width: parent.width
            spacing: Style.titleGap

            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("SeventhSlide is already running")
                color: Style.textStrong
                font.pixelSize: Style.fontTitle
            }
            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("It opens here by itself once the other copy has closed.")
                color: Style.text
                font.pixelSize: Style.fontBody
            }
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("“Open anyway” is for when the other copy has stopped responding. Outputs may then be "
                       + "shown twice, and what is changed in both copies can be lost. Sync is off in "
                       + "the copy opened that way, libraries cannot be added, renamed or removed in it, "
                       + "and it does not remember the library you switch to.")
            color: Style.textWarning
            font.pixelSize: Style.fontBody
        }
        Row {
            anchors.right: parent.right
            spacing: Style.modalPad

            AppButton {
                objectName: "openAnyway"
                size: "standard"
                label: qsTr("Open anyway")
                onClicked: {
                    root.openAnyway = true
                    root.close()
                }
            }
            AppButton {
                objectName: "close"
                size: "standard"
                label: qsTr("Close")
                primary: true
                onClicked: root.close()
            }
        }
    }
}
