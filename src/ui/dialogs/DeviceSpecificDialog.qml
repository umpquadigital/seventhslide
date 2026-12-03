pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A new device specific live source for the Live tab of a signage program:
// the name it is listed and remembered by (session.liveLibrary). Each
// signage machine shows it with a device of its own, picked as the program
// is sent to it.
AppDialog {
    id: root

    required property SessionFacade session

    property string name: ""
    /// One by that name is listed already.
    readonly property bool taken: !!root.session && root.session.liveLibrary.sources
                                  .some(s => s.kind === "device_specific" && s.name === root.name.trim())

    /// One added: ``result`` is session.liveLibrary.addDeviceSpecific's.
    signal saved(var result)

    function openNew() {
        root.name = ""
        root.open = true
    }

    title: qsTr("New device specific live")
    blurb: qsTr("A live source each signage machine shows with a device of its own, such as a "
                + "camera or capture card plugged into it. Which one is picked as the program is sent.")
    cardWidth: 500
    danger: false
    acceptLabel: qsTr("Add")
    acceptEnabled: root.name.trim().length > 0 && !root.taken
    onAccepted: root.saved(root.session.liveLibrary.addDeviceSpecific(root.name))

    GroupList {
        Layout.fillWidth: true

        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Name")
                DialogField {
                    objectName: "deviceSpecificName"
                    implicitWidth: Style.fieldLongW
                    text: root.name
                    placeholder: qsTr("Stage camera")
                    onEdited: v => root.name = v
                    onSubmitted: root.submit()
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: root.taken
        text: qsTr("One by that name is saved already.")
        color: Style.textDanger
        font.pixelSize: Style.fontSmall
        wrapMode: Text.Wrap
    }
}
