import QtQuick
import SeventhSlide

// Between a stack's Preview and its Program: the Transition button (key T).
Item {
    id: take
    /// Untyped: see tools/panel_refs.py.
    required property var column // ControllerColumn

    AppButton {
        id: transitionBtn
        objectName: "takeTransition"
        y: Math.round(take.height * 0.4 - transitionBtn.height / 2)
        width: parent.width
        size: "command"
        primary: true
        label: qsTr("Transition")
        splitMenu: true
        menuOpen: takeMenu.visible
        enabled: take.column.canTake
        onPressed: take.column.interacted()
        onClicked: take.column.take()
        onMenuClicked: {
            take.column.interacted()
            takeMenu.toggle()
        }

        TakeTransitionMenu {
            id: takeMenu
            objectName: "takeMenu"
            column: take.column
            anchorItem: transitionBtn
        }
    }

    // The stack is frozen, so the take will not show; a blank does not hold it
    // back, as it goes with its side. Under Transition, which it does not move.
    Text {
        objectName: "takeHeld"
        anchors.top: transitionBtn.bottom
        anchors.topMargin: 6
        width: parent.width
        visible: !!take.column.focusedEntry?.frozen
        text: qsTr("Frozen: the take will not show")
        color: Style.textWarning
        font.pixelSize: Style.fontCaption
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
    }
}
