import QtQuick
import SeventhSlide

// The buttons at the foot of a window or a dialog, right to left: the accept
// (Save, Delete, ...), Cancel, and an optional second way to accept. One look
// for every footer: plain Cancel, the accept in the primary blue or, for one
// that destroys (``danger``), in red, each at least Style.footerButtonW wide.
// ``closeOnly`` leaves a lone Close, which emits ``canceled``.
//
//   FooterButtons { acceptLabel: qsTr("Save"); onAccepted: save(); onCanceled: close() }
Row {
    id: footer

    property string acceptLabel: qsTr("Save")
    property string cancelLabel: qsTr("Cancel")
    property bool acceptEnabled: true
    /// The accept destroys something (delete, remove, discard).
    property bool danger: false
    property bool closeOnly: false
    /// A second way to accept, before Cancel: shown when it has a label.
    property string otherLabel: ""
    /// The buttons' objectNames, for a window's tests to find them by.
    property string cancelName: ""
    property string acceptName: ""

    signal accepted()
    signal canceled()
    signal otherChosen()

    spacing: 8
    layoutDirection: Qt.RightToLeft

    AppButton {
        objectName: footer.acceptName
        visible: !footer.closeOnly
        label: footer.acceptLabel
        danger: footer.danger
        primary: !footer.danger
        enabled: footer.acceptEnabled
        minWidth: Style.footerButtonW
        onClicked: footer.accepted()
    }
    AppButton {
        objectName: footer.cancelName
        label: footer.closeOnly ? qsTr("Close") : footer.cancelLabel
        minWidth: Style.footerButtonW
        onClicked: footer.canceled()
    }
    AppButton {
        visible: !footer.closeOnly && footer.otherLabel.length > 0
        label: footer.otherLabel
        minWidth: Style.footerButtonW
        onClicked: footer.otherChosen()
    }
}
