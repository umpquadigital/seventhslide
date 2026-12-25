pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Download from the internet: paste a link, look it up, and pick what to
// get - the best picture, a smaller one, or the sound alone. Video goes to
// Videos and sound to Audio, each into the folder that tab is showing.
// yt-dlp does the work (session.download); the downloads show in the bottom
// bar.
AppDialog {
    id: root

    required property SessionFacade session
    /// Where the files go: the folder each tab shows (-1: none).
    property var videoFolderId: -1
    property var audioFolderId: -1

    property string url: ""
    property var lookupId: -1
    property bool looking: false
    /// The lookup's result while it is the link's (see DownloadController).
    property var info: null
    property string error: ""
    /// What to get: 0 for the best picture, a height, or "audio".
    property var get: 0
    /// What to get of a link until another is picked: "audio" when opened
    /// from Audio, else the best picture.
    property var defaultGet: 0
    /// Advanced: a video's container, the sound's format.
    property bool advanced: false
    property string container: root.containers.length ? root.containers[0].value : ""
    property string audioFormat: root.audioFormats.length ? root.audioFormats[0].value : ""
    /// What each can be: ``[{value, label}]``, the first taken unless
    /// another is picked.
    readonly property var containers: root.session ? root.session.download.containers : []
    readonly property var audioFormats: root.session ? root.session.download.audioFormats : []

    readonly property bool audioOnly: root.get === "audio"

    /// A download started: ``requestId`` reports through
    /// session.download.downloadFinished.
    signal started(var requestId)

    /// Forget the link's look-up, stopping one under way, and what went wrong.
    function forget() {
        if (root.looking)
            root.session.download.stopLookup()
        root.looking = false
        root.lookupId = -1
        root.info = null
        root.error = ""
    }

    /// Open empty, getting the sound alone when ``audio`` (from Audio).
    function openDialog(audio) {
        root.url = ""
        root.defaultGet = audio ? "audio" : 0
        root.get = root.defaultGet
        root.forget()
        root.advanced = false
        root.container = root.containers.length ? root.containers[0].value : ""
        root.audioFormat = root.audioFormats.length ? root.audioFormats[0].value : ""
        root.open = true
    }

    function lookUp() {
        if (!root.session || !root.url.trim().length || root.looking)
            return
        root.forget()
        root.looking = true
        root.lookupId = root.session.download.lookupUrl(root.url)
    }

    /// Best, each smaller height, then Audio only.
    function getOptions() {
        if (!root.info)
            return []
        const heights = root.info.heights || []
        const out = [{
            value: 0,
            label: heights.length ? qsTr("Best (%1p)").arg(heights[0]) : qsTr("Best available")
        }]
        const smaller = root.info.playlist ? [1080, 720, 480] : heights.slice(1)
        for (const h of smaller)
            out.push({ value: h, label: qsTr("%1p").arg(h) })
        out.push({ value: "audio", label: qsTr("Audio only") })
        return out
    }

    Connections {
        target: root.session ? root.session.download : null
        function onLookupFinished(requestId, result) {
            if (requestId !== root.lookupId)
                return
            root.lookupId = -1
            root.looking = false
            if (!result.ok) {
                root.error = result.error
                return
            }
            root.info = result
            // Sound alone has no picture to choose.
            if (!result.hasVideo && !result.playlist)
                root.get = "audio"
        }
    }

    title: qsTr("Download from the internet")
    blurb: qsTr("Paste a link to a video or song from a supported site, then look it up.")
    cardWidth: Style.modalWideW
    // Accepting closes the dialog before it reads ``info``: what was looked up
    // is kept.
    onClosed: if (root.looking) root.forget()
    acceptLabel: qsTr("Download")
    acceptEnabled: !!root.info && !root.looking
    onAccepted: {
        const id = root.session.download.downloadUrl(root.url, {
            audioOnly: root.audioOnly,
            maxHeight: root.audioOnly ? 0 : root.get,
            playlist: !!root.info.playlist,
            container: root.container,
            audioFormat: root.audioFormat
        }, root.info.title, root.videoFolderId, root.audioFolderId)
        root.started(id)
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        DialogField {
            Layout.fillWidth: true
            text: root.url
            placeholder: qsTr("https://")
            onEdited: function (v) {
                root.url = v
                // A different link: what was looked up, and picked, is not its.
                root.forget()
                root.get = root.defaultGet
            }
            onSubmitted: root.lookUp()
        }
        AppButton {
            label: qsTr("Look up")
            enabled: root.url.trim().length > 0 && !root.looking
            onClicked: root.lookUp()
        }
    }

    // How the lookup is going, or why it did not work.
    Text {
        Layout.fillWidth: true
        visible: root.looking
        text: qsTr("Looking up…")
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
    }
    Text {
        Layout.fillWidth: true
        visible: root.error.length > 0
        text: root.error
        textFormat: Text.PlainText
        color: Style.textDanger
        font.pixelSize: Style.fontSmall
        wrapMode: Text.Wrap
    }

    // What the link holds, and what to get of it.
    GroupList {
        Layout.fillWidth: true
        Layout.topMargin: 4
        visible: !!root.info

        // The title over who posted it, and its length at the right,
        // centred on the two.
        GroupRow {
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 2
                spacing: 3
                Text {
                    Layout.fillWidth: true
                    text: root.info ? root.info.title : ""
                    textFormat: Text.PlainText
                    color: Style.textStrong
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: {
                        if (!root.info)
                            return ""
                        if (root.info.playlist)
                            return qsTr("A playlist of %n item(s)", "", root.info.items || 0)
                        return root.info.uploader || ""
                    }
                    textFormat: Text.PlainText
                    color: Style.textCaption
                    font.pixelSize: Style.fontSmall
                    elide: Text.ElideRight
                }
            }
            Text {
                Layout.leftMargin: 12
                Layout.alignment: Qt.AlignVCenter
                visible: text.length > 0
                text: root.info && !root.info.playlist
                      ? ConvertText.durationText(root.info.duration || 0) : ""
                color: Style.textSoft
                font.pixelSize: Style.fontBody
                font.features: { "tnum": 1 }
            }
        }
        SettingRow {
            label: qsTr("Get")
            OptionField {
                options: root.getOptions()
                value: root.get
                onPicked: v => root.get = v
            }
        }
        // Advanced: what the file comes as.
        GroupDisclosureRow {
            label: qsTr("Advanced")
            open: root.advanced
            onClicked: root.advanced = !root.advanced
        }
        SettingRow {
            visible: root.advanced && !root.audioOnly
            label: qsTr("Container")
            OptionField {
                options: root.containers
                value: root.container
                onPicked: v => root.container = v
            }
        }
        SettingRow {
            visible: root.advanced && root.audioOnly
            label: qsTr("Audio format")
            OptionField {
                options: root.audioFormats
                value: root.audioFormat
                onPicked: v => root.audioFormat = v
            }
        }
    }

    Text {
        Layout.fillWidth: true
        text: qsTr("Only download media your organization has the right to use.")
        color: Style.textFaint
        font.pixelSize: Style.fontSmall
        wrapMode: Text.Wrap
    }
}
