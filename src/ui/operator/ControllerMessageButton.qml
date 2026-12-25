pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The stage message: type it, send it, take it down. It shows where the theme
// or Freeform slide playing has {alert-message}. Lit while one is up.
AppButton {
    id: root
    /// The show whose message it is.
    required property ShowConsole show
    readonly property string up: root.show ? root.show.live.message : ""

    size: "compact"
    hint: qsTr("Message")
    icon: "message"
    toggled: menu.visible || root.up.length > 0
    enabled: !!root.show
    onClicked: menu.toggle()

    AppMenu {
        id: menu
        objectName: "messageMenu"
        anchorItem: root
        alignRight: true
        minWidth: 320
        property string draft: ""

        function send(text) {
            if (root.show)
                root.show.live.sendMessage(text)
            menu.close()
        }

        onAboutToShow: menu.draft = root.up
        // Over the operator window a menu leaves the keys where they were.
        onOpened: {
            field.focusInput()
            field.selectAll()
        }

        MenuHeading {
            text: qsTr("Message")
        }
        Column {
            width: parent.width
            padding: 8
            topPadding: 2
            spacing: 8

            DialogField {
                id: field
                objectName: "messageField"
                width: parent.width - 16
                placeholder: qsTr("Type a message")
                placeholderStays: true
                maximumLength: 500
                text: menu.draft
                onEdited: function (value) { menu.draft = value }
                onSubmitted: function (value) { menu.send(value) }
            }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 8
                spacing: 6
                AppButton {
                    objectName: "messageClear"
                    size: "compact"
                    label: qsTr("Clear")
                    enabled: root.up.length > 0
                    onClicked: menu.send("")
                }
                AppButton {
                    objectName: "messageSend"
                    size: "compact"
                    primary: true
                    label: qsTr("Send")
                    enabled: menu.draft.trim().length > 0
                    onClicked: menu.send(menu.draft)
                }
            }
        }
    }
}
