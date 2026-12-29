import QtQuick
import QtQuick.Dialogs
import SeventhSlide

// An SRT, RTMP or recording destination's settings. The streamer turns each
// choice into its encoder and connection settings (stream_settings.hpp).
Column {
    id: stream

    required property OutputDestinationsState dialog
    required property var dest
    /// The width the panel gives each control.
    property real controlW: Style.fieldMediumW

    readonly property var settings: (stream.dest && stream.dest.stream) || ({})
    readonly property bool srt: stream.dest?.type === "srt"
    readonly property bool rtmp: stream.dest?.type === "rtmp"
    readonly property bool recording: stream.dest?.type === "record"
    readonly property bool listening: stream.settings.mode !== "caller"
    property bool encryptPending: false
    readonly property bool encryptOn: !!stream.settings.encrypted || stream.encryptPending
    /// Encryption switched on but no passphrase given yet.
    readonly property bool passphraseMissing: stream.encryptPending && !stream.settings.encrypted

    function change(changes) {
        if (stream.dest)
            stream.dialog.change(() => stream.dialog.editor.setStream(stream.dest.id, changes))
    }

    function checkPassphrase() {
        if (stream.passphraseMissing)
            stream.dialog.reported(qsTr("A passphrase must be 10 to 79 characters long."))
    }

    // Per destination: a status update reloads the row, and must not undo
    // a switch the operator has just turned on.
    readonly property string destId: (stream.dest && stream.dest.id) || ""
    onDestIdChanged: stream.encryptPending = false

    FolderDialog {
        id: folderDialog
        title: qsTr("Record to a folder")
        currentFolder: stream.settings.folderUrl || ""
        onAccepted: stream.change({ folder: folderDialog.selectedFolder.toString() })
    }

    GroupHeading {
        text: stream.recording ? qsTr("Recording") : qsTr("Stream")
    }
    GroupList {
        SettingRow {
            visible: stream.recording
            label: qsTr("Folder")
            DropdownField {
                width: stream.controlW
                opensWindow: true
                icon: "folder"
                placeholder: !stream.settings.folder
                text: stream.settings.folder || qsTr("Choose a folder")
                onClicked: folderDialog.open()
            }
        }
        SettingRow {
            visible: stream.recording
            label: qsTr("File name")
            DialogField {
                width: stream.controlW
                text: stream.settings.fileName || ""
                placeholder: qsTr("Recording")
                onCommitted: function (v) {
                    if (v !== (stream.settings.fileName || ""))
                        stream.change({ fileName: v })
                }
            }
        }
        SettingRow {
            visible: stream.recording
            label: qsTr("File type")
            OptionField {
                width: stream.controlW
                value: stream.settings.format
                options: [
                    { value: "mp4", label: qsTr("MP4") },
                    { value: "mkv", label: qsTr("MKV") }
                ]
                onPicked: function (v) { stream.change({ format: v }) }
            }
        }
        SettingRow {
            visible: stream.rtmp
            label: qsTr("Server")
            DialogField {
                width: stream.controlW
                text: stream.settings.server || ""
                placeholder: qsTr("rtmps://… from the service")
                onCommitted: function (v) {
                    if (v !== (stream.settings.server || ""))
                        stream.change({ server: v })
                }
            }
        }
        // Never shown back: typing one replaces it.
        SettingRow {
            visible: stream.rtmp
            label: qsTr("Stream key")
            DialogField {
                width: stream.controlW
                password: true
                placeholder: stream.settings.hasKey ? qsTr("Set; type to change it")
                                                    : qsTr("From the service")
                onCommitted: function (v) {
                    if (v.length > 0)
                        stream.change({ streamKey: v })
                }
            }
        }
        SettingRow {
            visible: stream.srt
            label: qsTr("Connection")
            OptionField {
                width: stream.controlW
                value: stream.settings.mode
                options: [
                    { value: "listener", label: qsTr("Wait for a receiver") },
                    { value: "caller", label: qsTr("Send to a receiver") }
                ]
                onPicked: function (v) { stream.change({ mode: v }) }
            }
        }
        SettingRow {
            visible: stream.srt && !stream.listening
            label: qsTr("Address")
            DialogField {
                width: stream.controlW
                text: stream.settings.host || ""
                placeholder: qsTr("receiver.local or 192.168.1.20")
                onCommitted: function (v) {
                    if (v !== (stream.settings.host || ""))
                        stream.change({ host: v })
                }
            }
        }
        SettingRow {
            visible: stream.srt
            label: qsTr("Port")
            DialogField {
                width: Style.fieldShortW
                text: stream.settings.port !== undefined ? String(stream.settings.port) : ""
                maximumLength: 5
                onCommitted: function (v) {
                    if (v !== String(stream.settings.port))
                        stream.change({ port: v })
                }
            }
        }
        SettingRow {
            visible: stream.srt
            label: qsTr("Quality")
            OptionField {
                width: stream.controlW
                value: stream.settings.preset
                options: [
                    { value: "low_delay", label: qsTr("Low delay"), note: qsTr("Local network") },
                    { value: "reliable", label: qsTr("Reliable"), note: qsTr("Internet") }
                ]
                onPicked: function (v) { stream.change({ preset: v }) }
            }
        }
        SettingRow {
            visible: stream.srt || stream.recording
            label: qsTr("Video")
            OptionField {
                // Said in the field while this computer's encoders are
                // tried, so nothing below moves when they are known.
                readonly property bool checking: stream.dialog.streamCodecs.length === 0
                width: stream.controlW
                enabled: !checking
                value: checking ? "" : stream.settings.codec
                options: checking ? [{ value: "", label: qsTr("Checking…") }]
                                  : stream.dialog.streamCodecOptions()
                onPicked: function (v) { stream.change({ codec: v }) }
            }
        }
        SettingRow {
            label: qsTr("Bitrate")
            OptionField {
                width: stream.controlW
                value: stream.settings.bitrateKbps || 0
                options: stream.dialog.streamBitrateOptions(stream.dest)
                onPicked: function (v) { stream.change({ bitrateKbps: v }) }
            }
        }
        SettingRow {
            visible: stream.srt
            label: qsTr("Encryption")
            ToggleSwitch {
                checked: stream.encryptOn
                onToggled: {
                    if (stream.settings.encrypted) {
                        stream.encryptPending = false
                        stream.change({ passphrase: "" })
                    } else {
                        stream.encryptPending = !stream.encryptPending
                    }
                }
            }
        }
        // The passphrase is never shown back: typing one replaces it.
        SettingRow {
            visible: stream.srt && stream.encryptOn
            label: qsTr("Passphrase")
            DialogField {
                width: stream.controlW
                password: true
                placeholder: stream.settings.encrypted ? qsTr("Set; type to change it")
                                                       : qsTr("10 to 79 characters")
                onCommitted: function (v) {
                    if (v.length > 0 && stream.encryptOn)
                        stream.change({ passphrase: v })
                }
            }
        }
    }
}
