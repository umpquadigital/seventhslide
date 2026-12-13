import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import SeventhSlide

// Export as images, from a library tab. One group, as Service Settings'
// Export page has it: what is exported (its glyph, its name and what it is)
// over the output its slides are drawn for. Export… then asks where the ZIP
// file goes. The tab starts the export with what was chosen (``chosen``) and
// hears how it went from session.exporter.
AppDialog {
    id: root

    required property SessionFacade session
    /// The library show: what is exported is drawn for its outputs.
    readonly property ShowConsole libraryShow: root.session ? root.session.libraryShow : null
    /// What is exported, as the group's first row names it: a song's title,
    /// "3 songs", a passage.
    property string subject: ""
    /// What that is, under it ("Song", "Bible passage"); none when empty.
    property string detail: ""
    /// Its glyph (an Icons name): the library tab's kind's.
    property string icon: ""
    /// What the ZIP file is named for (a song's title, "Songs").
    property string fileTitle: ""
    /// The output whose slides are exported; "" for every output. Kept from
    /// one export to the next.
    property string outputId: ""

    /// Export the slides of output ``outputId`` (empty: every output) to
    /// ``file``.
    signal chosen(string outputId, string file)

    title: qsTr("Export as images")
    acceptLabel: qsTr("Export…")
    cardWidth: Style.modalWideW

    /// Ask about exporting ``subject`` (``detail`` says what it is, ``icon``
    /// is its glyph), naming the file for ``fileTitle``.
    function openFor(subject, detail, icon, fileTitle) {
        root.subject = subject
        root.detail = detail
        root.icon = icon
        root.fileTitle = fileTitle
        root.open = true
    }

    onAccepted: {
        saveDialog.selectedFile = root.session.exporter.suggestedFile(root.fileTitle)
        saveDialog.open()
    }

    GroupList {
        Layout.fillWidth: true

        // What is exported.
        GroupRow {
            HandleTile {
                iconSource: Icons.url(root.icon, Style.textSoft, 2)
            }
            Column {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    width: parent.width
                    text: root.subject
                    color: Style.textBright
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    // A song's title or a passage, as typed.
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    visible: root.detail.length > 0
                    text: root.detail
                    color: Style.textCaption
                    font.pixelSize: Style.fontSmall
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                }
            }
        }

        SettingRow {
            label: qsTr("Slides as shown on")
            OutputPickField {
                implicitWidth: Style.fieldLongW
                outputs: root.libraryShow ? root.libraryShow.outputs : null
                value: root.outputId
                onPicked: function (value) { root.outputId = value }
            }
        }
    }

    FileDialog {
        id: saveDialog
        title: qsTr("Export as images")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("ZIP files (*.zip)")]
        defaultSuffix: "zip"
        onAccepted: root.chosen(root.outputId, saveDialog.selectedFile.toString())
    }
}
