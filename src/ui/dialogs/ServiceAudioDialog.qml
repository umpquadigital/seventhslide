pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// How a service's audio fades on one output, over Service Settings: Fade in,
// Fade out, Overlap and whether Play and Pause fade. One left empty follows
// the output's own (its General page); an audio file's own come first. Done
// hands them to ``fades``, which Service Settings keeps on its Save.
AppDialog {
    id: root

    required property ServiceAudioState fades

    /// The output edited.
    property string outputId: ""
    /// As typed: {fade_in_ms, fade_out_ms, overlap_ms}, each "" to follow the
    /// output's own, and on_play_pause "on", "off" or "" (the output's).
    property var typed: root.fades.fadesAsTyped(null)

    /// Open on output ``outputId`` (named ``outputName``), with what the
    /// service sets there now.
    function openFor(outputId, outputName) {
        root.outputId = outputId
        root.title = qsTr("Audio on %1").arg(outputName)
        root.typed = Object.assign({}, root.fades.draft[outputId] || root.fades.fadesAsTyped(null))
        root.open = true
    }

    function setFade(key, text) {
        const next = Object.assign({}, root.typed)
        next[key] = text
        root.typed = next
    }

    blurb: qsTr("How audio fades on this screen while the service is open. Anything "
                + "left empty follows the screen’s own.")
    cardWidth: 460
    danger: false
    acceptLabel: qsTr("Done")
    onAccepted: root.fades.setFades(root.outputId, root.typed)

    GroupList {
        Layout.fillWidth: true

        Repeater {
            model: [
                { key: "fade_in_ms", label: qsTr("Fade in") },
                { key: "fade_out_ms", label: qsTr("Fade out") },
                { key: "overlap_ms", label: qsTr("Overlap") }
            ]
            delegate: GroupRow {
                id: fadeRow
                required property var modelData
                FormRow {
                    Layout.fillWidth: true
                    label: fadeRow.modelData.label
                    FadeField {
                        objectName: "serviceAudio_" + fadeRow.modelData.key
                        ms: root.typed[fadeRow.modelData.key]
                        placeholder: qsTr("Output")
                        onEdited: function (v) { root.setFade(fadeRow.modelData.key, v) }
                        onSubmitted: root.submit()
                    }
                }
            }
        }
        SettingRow {
            label: qsTr("Fades apply to play/pause")
            OptionField {
                objectName: "serviceAudio_on_play_pause"
                implicitWidth: Style.fieldShortW
                options: [
                    { value: "", label: qsTr("Output’s") },
                    { value: "on", label: qsTr("On") },
                    { value: "off", label: qsTr("Off") }
                ]
                value: root.typed.on_play_pause
                onPicked: function (v) { root.setFade("on_play_pause", v) }
            }
        }
    }
}
