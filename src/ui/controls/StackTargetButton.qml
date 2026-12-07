pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide
import "../js/Stacks.js" as Stacks

// Toolbar send-to target: arm a stack for library and controller sends.
// Service rundown pins still win. Hidden while only one stack exists.
Item {
    id: root
    /// The show whose stacks it offers.
    required property ShowConsole show

    readonly property bool active: !!(show && show.stacks.all && show.stacks.all.length >= 2)
    readonly property string armedId: show ? show.stacks.armedSendToId : ""
    readonly property var armedStack: show ? Stacks.findById(show.stacks.all, armedId) : null

    visible: active
    implicitWidth: active ? btn.width : 0
    implicitHeight: active ? btn.height : 0
    width: implicitWidth
    height: implicitHeight

    AppButton {
        id: btn
        hint: root.armedStack ? qsTr("Send to %1").arg(Stacks.displayName(root.armedStack)) : qsTr("Send to")
        size: "compact"
        toggled: root.armedId.length > 0
        iconSource: {
            if (!root.show)
                return ""
            if (root.armedStack)
                return Icons.url(root.armedStack.icon, Style.textStrong, 2)
            return Icons.url("sendTo", Style.iconSoft, 2)
        }
        onClicked: {
            if (targetMenu.opened)
                targetMenu.close()
            else
                targetMenu.openAt()
        }
    }

    StackSendMenu {
        id: targetMenu
        objectName: "sendToMenu"
        show: root.show
        anchorItem: btn
        chosenId: root.armedId
        // Picking the armed stack again disarms it.
        onPicked: function (stackId) {
            if (root.show)
                root.show.stacks.armSendTo(stackId === root.armedId ? "" : stackId)
        }
    }
}
