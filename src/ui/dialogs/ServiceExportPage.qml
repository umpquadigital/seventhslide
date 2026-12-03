pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs
import SeventhSlide

// Export page of Service Settings: one group that asks what the service is
// exported as (a package for another library, or its slides as images) with
// that kind's settings under it, and one Export button. ServiceExportState
// runs the export, which the bottom bar shows; this page asks where the file
// goes.
ScrollPage {
    id: page

    required property ServiceExportState dialog

    readonly property bool _images: page.dialog.kind === "images"

    PageHeader {
        width: page.columnWidth
        title: qsTr("Export")
        text: qsTr("Save a copy of this service to share with another library or use elsewhere.")
    }

    // A gap under the header.
    Item {
        width: 1
        height: 14
    }

    GroupList {
        width: page.columnWidth

        SettingRow {
            label: qsTr("Export as")
            OptionField {
                implicitWidth: Style.fieldLongW
                options: [{ value: "package", label: qsTr("Service package") },
                          { value: "images", label: qsTr("Slide images") }]
                value: page.dialog.kind
                onPicked: function (value) { page.dialog.kind = value }
            }
        }
        SettingRow {
            visible: page._images
            label: qsTr("Slides as shown on")
            OutputPickField {
                implicitWidth: Style.fieldLongW
                outputs: page.dialog.libraryShow ? page.dialog.libraryShow.outputs : null
                value: page.dialog.outputId
                onPicked: function (value) { page.dialog.outputId = value }
            }
        }
    }

    // The one action, at the group's right edge under its controls.
    Item {
        width: page.columnWidth
        implicitHeight: exportButton.height + 12

        AppButton {
            id: exportButton
            objectName: "serviceExportButton"
            anchors.right: parent.right
            y: 12
            size: "control"
            primary: true
            label: qsTr("Export…")
            iconSource: Icons.url("export", exportButton.ink)
            onClicked: {
                saveDialog.selectedFile = page.dialog.suggestedFile()
                saveDialog.open()
            }
        }
    }

    FileDialog {
        id: saveDialog
        title: page._images ? qsTr("Export the service as images")
                            : qsTr("Export the service as a package")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("ZIP files (*.zip)")]
        defaultSuffix: "zip"
        onAccepted: page.dialog.exportTo(saveDialog.selectedFile.toString())
    }
}
