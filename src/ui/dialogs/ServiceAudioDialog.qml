pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide
import "../js/Fades.js" as Fades

// How a service's audio fades on one output, over Service Settings: Fade in,
// Fade out, Overlap and whether Play and Pause fade. One left empty follows
// the output's own (its General page); an audio file's own come first. Done
// hands them to ``fades``, which Service Settings keeps on its Save.
AppDialog {
    id: root

    required property ServiceAudioState fades

    /// The output edited.
    property string outputId: ""
    /// As typed (js/Fades.js): each "" to follow the output's own.
    property var typed: Fades.typed(null)

    /// Open on output ``outputId`` (named ``outputName``), with what the
    /// service sets there now.
    function openFor(outputId, outputName) {
        root.outputId = outputId
        root.title = qsTr("Audio on %1").arg(outputName)
        root.typed = Object.assign({}, root.fades.draft[outputId] || Fades.typed(null))
        root.open = true
    }

    function setFade(key, text) {
        root.typed = Fades.withField(root.typed, key, text)
    }

    blurb: qsTr("How audio fades on this screen while the service is open. Anything "
                + "left empty follows the screen’s own.")
    cardWidth: 460
    danger: false
    acceptLabel: qsTr("Done")
    onAccepted: root.fades.setFades(root.outputId, root.typed)

    GroupList {
        Layout.fillWidth: true

        FadeRows {
            typed: root.typed
            placeholder: qsTr("Output")
            namePrefix: "serviceAudio_"
            onEdited: (key, v) => root.setFade(key, v)
            onSubmitted: root.submit()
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
