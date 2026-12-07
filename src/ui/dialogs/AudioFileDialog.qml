pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/Fades.js" as Fades

// An audio file in the Library, edited: its name (the extension kept) and
// the fades it sets for itself wherever it plays. A fade left empty follows
// the open service's, then each output's. What Save does is the caller's
// (``saved``).
AppDialog {
    id: root

    /// The file edited (its name in the library's audio folder).
    property string filename: ""
    /// Its title without the extension, as typed, and the extension kept.
    property string stem: ""
    property string extension: ""
    /// Its own fades, as typed (js/Fades.js): each "" for none of its own.
    property var fades: Fades.typed(null)

    /// Save: the title typed (without the extension), and the fades typed
    /// as numbers, only those set.
    signal saved(string stem, var fades)

    /// Open on ``filename``, titled ``stem`` + ``extension``, with ``own``
    /// ({key: ms}, the fields it sets).
    function openFor(filename, stem, extension, own) {
        root.filename = filename
        root.stem = stem
        root.extension = extension
        root.fades = Fades.typed(own)
        root.open = true
    }

    function setFade(key, text) {
        root.fades = Fades.withField(root.fades, key, text)
    }

    title: qsTr("Edit audio file")
    cardWidth: 460
    danger: false
    acceptLabel: qsTr("Save")
    acceptEnabled: root.stem.trim().length > 0
    onAccepted: root.saved(root.stem.trim(), Fades.stored(root.fades))

    GroupList {
        Layout.fillWidth: true

        GroupRow {
            FormRow {
                Layout.fillWidth: true
                label: qsTr("Name")
                RowLayout {
                    spacing: 4
                    DialogField {
                        objectName: "audioFileName"
                        implicitWidth: Style.fieldLongW
                        text: root.stem
                        onEdited: v => root.stem = v
                        onSubmitted: root.submit()
                    }
                    Text {
                        visible: root.extension.length > 0
                        text: root.extension
                        color: Style.textMuted
                        font.pixelSize: Style.fontBody
                    }
                }
            }
        }
        FadeRows {
            typed: root.fades
            placeholder: qsTr("Default")
            namePrefix: "audioFile_"
            onEdited: (key, v) => root.setFade(key, v)
            onSubmitted: root.submit()
        }
        SettingRow {
            label: qsTr("Fades apply to play/pause")
            OptionField {
                objectName: "audioFile_on_play_pause"
                implicitWidth: Style.fieldShortW
                options: [
                    { value: "", label: qsTr("Default") },
                    { value: "on", label: qsTr("On") },
                    { value: "off", label: qsTr("Off") }
                ]
                value: root.fades.on_play_pause
                onPicked: function (v) { root.setFade("on_play_pause", v) }
            }
        }
    }
}
