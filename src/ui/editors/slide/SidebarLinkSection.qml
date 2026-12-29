import QtQuick
import QtQuick.Dialogs
import SeventhSlide

// The text file or news feed a text box's words are read from.
SidebarSection {
    id: sec
    visible: sec.side.staticText && !sec.side.linkedText
    sectionId: "link"
    title: qsTr("Linked text")

    readonly property string source: String(sec.side.sel.text_link)
    readonly property string file: String(sec.side.sel.text_link_file || "")

    SidebarChoiceRow {
        label: qsTr("Source")
        controlName: "sideLinkSource"
        dialog: sec.dialog
        prop: "text_link"
        options: [
            { value: "none", label: qsTr("None") },
            { value: "file", label: qsTr("Text file") },
            { value: "feed", label: qsTr("RSS feed") }
        ]
    }
    SidebarRow {
        visible: sec.source === "file"
        label: sec.file.length ? sec.file.replace(/^.*[\\/]/, "") : qsTr("No file")
        AppButton {
            objectName: "sideLinkFile"
            size: "compact"
            label: qsTr("Choose…")
            onClicked: fileDialog.open()
        }
    }
    SidebarRow {
        visible: sec.source === "feed"
        label: qsTr("Address")
        DialogField {
            objectName: "sideLinkUrl"
            width: 170
            placeholder: "https://"
            text: String(sec.side.sel.text_link_url)
            onCommitted: function (v) {
                if (v !== sec.side.sel.text_link_url)
                    sec.dialog.setProp("text_link_url", v)
            }
        }
    }
    SidebarNumberRow {
        visible: sec.source === "feed"
        label: qsTr("Items")
        controlName: "sideLinkItems"
        dialog: sec.dialog
        prop: "text_link_items"
    }
    SidebarToggleRow {
        visible: sec.source === "feed"
        label: qsTr("Descriptions")
        controlName: "sideLinkDescriptions"
        dialog: sec.dialog
        prop: "text_link_descriptions"
    }
    SidebarNumberRow {
        visible: sec.source === "feed"
        label: qsTr("Refresh every")
        controlName: "sideLinkSeconds"
        dialog: sec.dialog
        prop: "text_link_seconds"
        unit: "s"
        step: 5
    }

    FileDialog {
        id: fileDialog
        objectName: "sideLinkFileDialog"
        title: qsTr("Choose text file")
        nameFilters: [qsTr("Text files (%1)").arg("*.txt")]
        onAccepted: {
            sec.dialog.report(sec.dialog.edit.objects.linkToFile(selectedFile))
            sec.dialog.keyFocusRequested()
        }
        // The keys come back to the editor with the chooser gone.
        onRejected: sec.dialog.keyFocusRequested()
    }
}
