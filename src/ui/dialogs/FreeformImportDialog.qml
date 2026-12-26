pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SeventhSlide

// Import a Freeform file (.ssff, .ssfb) or a service's package (.zip):
// ``start`` asks which file, session.freeformImport reads it, and this shows
// what it holds: its items to tick, unless it is one item alone, and beside
// them where they go. A service goes to the services, its items to the
// Freeform library, or both; the items go in a folder, and each of the file's
// outputs to one here of exactly its shape, or Don't import. Import brings
// what was chosen; Cancel brings nothing.
AppDialog {
    id: root

    required property SessionFacade session

    /// ``fileRead``'s summary of the file read.
    property var summary: ({})
    /// Each file output's target here, by place: an output id, or "".
    property var mapping: []
    property string folderName: ""
    /// Where a service and its items go: 0 the services, 1 the Freeform
    /// library, 2 both.
    property int addTo: 2
    readonly property bool addService: !!root.service && root.addTo !== 1
    readonly property bool addItems: !root.service || root.addTo !== 0
    /// The read or import this window waits for.
    property int readRequest: -1
    property int importRequest: -1

    readonly property var items: root.summary.items ?? []
    readonly property alias chosen: itemTicks.chosen
    readonly property var fileOutputs: root.summary.outputs ?? []
    readonly property var service: root.summary.service ?? null
    /// One item and no service: named, with nothing to tick.
    readonly property bool single: root.items.length === 1 && !root.service
    readonly property bool listed: root.items.length > 0 && !root.single
    /// Its one output is a row of its own, not a list of outputs.
    readonly property bool oneOutput: root.single && root.fileOutputs.length === 1
    /// The file's outputs with their ``place`` in it, first those that no
    /// output here fits.
    readonly property var outputRows: {
        const all = root.fileOutputs.map((o, place) => Object.assign({ place: place }, o))
        return all.filter(o => o.choices.length === 0).concat(all.filter(o => o.choices.length > 0))
    }
    readonly property int fieldW: root.listed ? Style.fieldMediumW : Style.fieldLongW
    readonly property bool anyOutput: root.mapping.some(id => id.length > 0)

    /// What an import came to: ``importFinished``' result, when it worked.
    signal imported(var result)
    /// Why a read or an import did not happen, for the window that opened this.
    signal failed(string why)

    readonly property bool busy: !!root.session && root.session.freeformImport.busy
    /// Items are chosen but no output for them: what Import waits for.
    readonly property bool needsOutput: root.chosen.length > 0 && !root.anyOutput

    /// Ask which file to import, then read it. Not while another is being
    /// read or brought in: the bar shows that one, and can stop it.
    function start() {
        if (!root.busy)
            fileDialog.open()
    }

    function read(url) {
        if (!root.busy)
            root.readRequest = root.session.freeformImport.readFile(url)
    }

    function show(summary) {
        // The last file's targets go before its outputs do.
        root.mapping = []
        root.summary = summary
        itemTicks.reset()
        root.mapping = (summary.outputs ?? []).map(o => o.suggested)
        root.folderName = summary.defaultFolderName ?? ""
        root.addTo = 2
        side.contentY = 0
        root.open = true
    }

    /// Output ``place`` of the file goes to ``id`` here ("": not imported).
    /// An output here takes one: another row that had it lets it go.
    function choose(place, id) {
        root.mapping = root.mapping.map((taken, i) => i === place ? id : taken === id ? "" : taken)
    }

    /// The name of the file output that has output ``id`` here, other than ``place``'s.
    function takenBy(place, id) {
        const at = root.mapping.findIndex((taken, i) => i !== place && taken === id)
        return at >= 0 ? root.fileOutputs[at].name : ""
    }

    /// What an import came to, for people: what it made, then what it left out.
    function describe(result) {
        const parts = []
        if (result.items > 0)
            parts.push(qsTr("%n Freeform item(s) added.", "", result.items))
        if (result.serviceId >= 0)
            parts.push(qsTr("The service is in the service list."))
        if (result.files > 0)
            parts.push(qsTr("%n file(s) added to the library.", "", result.files))
        if (result.fonts > 0)
            parts.push(qsTr("%n font(s) are being added.", "", result.fonts))
        const lines = [parts.join(" ")]
        return lines.concat(result.notes ?? []).join("\n")
    }

    title: root.service ? qsTr("Import service") : qsTr("Import Freeform")
    cardWidth: root.listed ? Style.modalWidestW : Style.modalWideW
    maxCardHeight: Math.min(480, root.height - 80)
    closeOnScrim: false
    acceptLabel: qsTr("Import")
    // Items need an output to land on; a service's other rows need none.
    acceptEnabled: root.chosen.length > 0 ? root.anyOutput : root.addService
    onAccepted: {
        root.importRequest = root.session.freeformImport.importRead({
            items: root.chosen,
            mapping: root.mapping,
            folderName: root.folderName,
            addService: root.addService,
            addItemsToLibrary: root.addItems
        })
    }
    // After ``accepted``, which closing comes before: what was read is let go
    // of once the import has its own hold on it.
    onClosed: Qt.callLater(() => root.session.freeformImport.discardRead())

    Connections {
        target: root.session ? root.session.freeformImport : null
        function onFileRead(requestId, summary) {
            if (requestId !== root.readRequest)
                return
            root.readRequest = -1
            if (summary.error)
                root.failed(summary.error)
            else
                root.show(summary)
        }
        function onImportFinished(requestId, result) {
            if (requestId !== root.importRequest)
                return
            root.importRequest = -1
            if (!result.ok) {
                root.failed(result.error)
                return
            }
            root.imported(result)
        }
    }

    /// Where an output of the file goes here, or that none here has its shape.
    component OutputRow: SettingRow {
        id: outputRow
        required property var modelData

        label: root.oneOutput ? qsTr("Output") : outputRow.modelData.name || outputRow.modelData.shape

        OptionField {
            objectName: "freeformImportOutput" + outputRow.modelData.place
            visible: outputRow.modelData.choices.length > 0
            implicitWidth: root.fieldW
            value: root.mapping[outputRow.modelData.place] ?? ""
            options: outputRow.modelData.choices.map(c => ({
                value: c.id,
                label: c.name,
                note: root.takenBy(outputRow.modelData.place, c.id).length > 0
                      ? qsTr("for %1").arg(root.takenBy(outputRow.modelData.place, c.id)) : c.size
            })).concat([{ value: "", label: qsTr("Don't import"), note: "" }])
            onPicked: function (value) { root.choose(outputRow.modelData.place, value) }
        }
        Text {
            visible: outputRow.modelData.choices.length === 0
            width: root.fieldW
            height: Style.controlH
            verticalAlignment: Text.AlignVCenter
            text: qsTr("No %1 output").arg(outputRow.modelData.shape)
            color: Style.textWarning
            font.pixelSize: Style.fontSmall
        }
    }

    component Warning: NoteText {
        width: parent ? parent.width : implicitWidth
        topPadding: 10
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: 14

        TickList {
            id: itemTicks
            objectName: "freeformImportTicks"
            visible: root.listed
            title: qsTr("Items")
            rows: root.items.map(item => ({
                key: item.index,
                tickable: !item.refusal,
                title: item.name,
                subtitle: item.refusal,
                subtitleInk: Style.textWarning,
                picture: item.preview
            }))
            allName: "freeformImportAll"
            listName: "freeformImportItems"
        }

        // Where it goes, in one column that scrolls when the card is too short.
        Flickable {
            id: side
            objectName: "freeformImportSide"
            Layout.fillWidth: !root.listed
            Layout.fillHeight: true
            Layout.preferredWidth: 310 + Style.scrollGutter(side)
            Layout.preferredHeight: sideColumn.implicitHeight
            contentWidth: side.width - Style.scrollGutter(side)
            contentHeight: sideColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            ScrollBar.vertical: AppScrollBar { stickyGutter: false }

            Column {
                id: sideColumn
                width: side.contentWidth

                GroupHeading {
                    visible: placeList.visible && !root.oneOutput
                    // Level with the title on the items' bar.
                    topGap: 8
                    text: root.service ? qsTr("Service") : root.single ? qsTr("Item") : qsTr("Library")
                }
                GroupList {
                    id: placeList
                    width: parent.width
                    visible: !!root.service || root.single || itemTicks.tickable.length > 0

                    GroupRow {
                        id: itemRow
                        readonly property var item: root.single ? root.items[0] : ({})
                        visible: root.single

                        Image {
                            visible: !!itemRow.item.preview
                            Layout.preferredWidth: 64
                            Layout.preferredHeight: 36
                            source: itemRow.item.preview ?? ""
                            sourceSize.height: 72
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Text {
                                Layout.fillWidth: true
                                text: itemRow.item.name ?? ""
                                color: Style.textBright
                                font.pixelSize: Style.fontBody
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                textFormat: Text.PlainText
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: itemRow.item.refusal ?? ""
                                color: Style.textWarning
                                font.pixelSize: Style.fontSmall
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                        }
                    }
                    SettingRow {
                        visible: !!root.service
                        label: qsTr("Name")
                        Text {
                            width: Math.min(implicitWidth, root.fieldW)
                            text: root.service ? root.service.name : ""
                            color: Style.textBright
                            font.pixelSize: Style.fontBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                        }
                    }
                    SettingRow {
                        visible: !!root.service && itemTicks.tickable.length > 0
                        label: qsTr("Add to")
                        SegmentedControl {
                            objectName: "freeformImportAddTo"
                            implicitWidth: root.fieldW
                            stretch: true
                            options: [qsTr("Services"), qsTr("Library"), qsTr("Both")]
                            current: root.addTo
                            onChosen: function (index) { root.addTo = index }
                        }
                    }
                    SettingRow {
                        visible: root.addItems && itemTicks.tickable.length > 0
                        label: qsTr("Folder")
                        DialogField {
                            objectName: "freeformImportFolder"
                            implicitWidth: root.fieldW
                            text: root.folderName
                            placeholder: qsTr("Freeform library")
                            onEdited: function (value) { root.folderName = value }
                            onSubmitted: root.submit()
                        }
                    }
                    Repeater {
                        model: root.oneOutput ? root.outputRows : []
                        delegate: OutputRow {}
                    }
                }

                GroupHeading {
                    visible: outputList.visible
                    text: qsTr("Outputs")
                }
                GroupList {
                    id: outputList
                    width: parent.width
                    visible: !root.oneOutput && root.outputRows.length > 0
                    Repeater {
                        model: root.oneOutput ? [] : root.outputRows
                        delegate: OutputRow {}
                    }
                }

                Warning {
                    objectName: "freeformImportNeedsOutput"
                    text: !root.needsOutput ? ""
                        : root.outputRows.some(o => o.choices.length > 0) ? qsTr("Choose at least one output.")
                        : root.addService ? qsTr("Untick the items to import the service without them.")
                        : root.outputRows.length === 0 ? qsTr("The file has no outputs for its items.") : ""
                }
                Warning {
                    objectName: "freeformImportNotes"
                    text: (root.summary.notIncluded ?? []).concat(root.service ? root.service.notes : []).join("\n")
                }
            }
        }
    }

    FileDialog {
        id: fileDialog
        title: qsTr("Import Freeform")
        currentFolder: root.session ? root.session.exporter.lastFolder : ""
        nameFilters: {
            if (!root.session)
                return []
            const freeform = root.session.freeformImport.freeformFilePatterns()
            const packages = root.session.freeformImport.packageFilePatterns()
            return [qsTr("Freeform files and service packages (%1 %2)").arg(freeform).arg(packages),
                    qsTr("Freeform files (%1)").arg(freeform),
                    qsTr("Service packages (%1)").arg(packages)]
        }
        onAccepted: root.read(fileDialog.selectedFile.toString())
    }
}
