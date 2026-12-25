pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// An audio fade set's lengths in a form: Fade in, Fade out and Overlap, a
// SettingRow each, in the GroupList it is declared in (a Repeater, its rows go
// where it is). ``typed`` is the set as js/Fades.js types it, in milliseconds;
// its fields show seconds, a tenth of a second a step. ``edited(key, text)``
// hands one back as typed, "" when emptied.
//
//   GroupList { FadeRows { typed: form; onEdited: (k, v) => form = Fades.withField(form, k, v) } }
Repeater {
    id: rows

    property var typed: ({})
    /// What an empty field shows: what it follows.
    property string placeholder: ""
    /// Off for an output's, which sets them all.
    property bool allowEmpty: true
    /// Each field's objectName is this before its key ("audioFile_fade_in_ms").
    property string namePrefix: ""

    signal edited(string key, string text)
    /// Enter in a field.
    signal submitted()

    model: [
        { key: "fade_in_ms", label: qsTr("Fade in") },
        { key: "fade_out_ms", label: qsTr("Fade out") },
        { key: "overlap_ms", label: qsTr("Overlap") }
    ]
    delegate: SettingRow {
        id: fadeRow
        required property var modelData
        /// NaN for none of its own.
        readonly property real ms: parseInt(rows.typed[fadeRow.modelData.key], 10)
        label: fadeRow.modelData.label
        NumberField {
            objectName: rows.namePrefix + fadeRow.modelData.key
            compact: true
            height: Style.controlH
            fieldWidth: Style.fieldShortW
            unit: qsTr("s")
            displayScale: 0.001
            decimals: 3
            trimZeros: true
            step: 100
            minValue: 0
            maxValue: 60000
            live: true
            tabFocus: true
            allowEmpty: rows.allowEmpty
            placeholder: rows.placeholder
            empty: isNaN(fadeRow.ms)
            value: isNaN(fadeRow.ms) ? 0 : fadeRow.ms
            onCommit: function (n) { rows.edited(fadeRow.modelData.key, String(n)) }
            onCleared: rows.edited(fadeRow.modelData.key, "")
            onSubmitted: rows.submitted()
        }
    }
}
