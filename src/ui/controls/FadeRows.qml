pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// An audio fade set's lengths in a form: Fade in, Fade out and Overlap, a
// GroupRow each with a FadeField, in the GroupList it is declared in (a
// Repeater, its rows go where it is). ``typed`` is the set as js/Fades.js
// types it; ``edited(key, text)`` hands one back as typed.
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
    delegate: GroupRow {
        id: fadeRow
        required property var modelData
        FormRow {
            Layout.fillWidth: true
            label: fadeRow.modelData.label
            FadeField {
                objectName: rows.namePrefix + fadeRow.modelData.key
                ms: rows.typed[fadeRow.modelData.key]
                placeholder: rows.placeholder
                allowEmpty: rows.allowEmpty
                onEdited: function (v) { rows.edited(fadeRow.modelData.key, v) }
                onSubmitted: rows.submitted()
            }
        }
    }
}
