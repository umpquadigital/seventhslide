import QtQuick
import QtQuick.Window
import SeventhSlide

// The buttons at the foot of a window or a dialog, right to left: the accept
// (Save, Delete, ...), Cancel, and an optional second way to accept. One look
// for every footer: plain Cancel, the accept in the primary blue or, for one
// that destroys (``danger``), in red, each at least Style.footerButtonW wide.
// ``closeOnly`` leaves a lone Close, which emits ``canceled``.
//
// An editor's Save answers Ctrl+S (Command+S on macOS): ``saveKeyScope`` is
// the editor, and while the keys are in it (a field being typed in
// included, a window over it such as a picker not) and the accept is shown
// and enabled, the key emits ``accepted`` as the button does. The button's
// tip names the key.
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
    /// The editor whose Save the accept is, for Ctrl+S; null, no key.
    property Item saveKeyScope: null

    /// The keys are in ``saveKeyScope``: its own, or an item's inside it
    /// that is not in a window over it.
    readonly property bool _keysInScope: {
        const scope = footer.saveKeyScope
        if (!scope)
            return false
        for (let item = footer.Window.activeFocusItem; item; item = item.parent) {
            if (item === scope)
                return true
            if (item instanceof ModalWindow)
                return false
        }
        return false
    }

    signal accepted()
    signal canceled()
    signal otherChosen()

    spacing: 8
    layoutDirection: Qt.RightToLeft

    Shortcut {
        id: saveKey
        // Every binding the platform gives Save (macOS has more than one).
        sequences: footer.saveKeyScope ? [StandardKey.Save] : []
        context: Qt.WindowShortcut
        enabled: footer._keysInScope && acceptButton.visible && acceptButton.enabled
        onActivated: footer.accepted()
    }

    AppButton {
        id: acceptButton
        objectName: footer.acceptName
        visible: !footer.closeOnly
        label: footer.acceptLabel
        hint: footer.saveKeyScope ? Platform.shortcutText("Ctrl+S") : ""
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
