import QtQuick
import SeventhSlide

// A GroupRow that is one FormRow: a setting's label, an optional hint under
// it, and its control (declared inside) at the right edge. Use it for every
// grouped row that is just a label and its control.
//
//   GroupList { SettingRow { label: qsTr("Name"); DialogField { width: ... } } }
GroupRow {
    id: setting

    required property string label
    property alias hint: form.hint
    property alias hintInk: form.hintInk
    default property alias control: form.control

    FormRow {
        id: form
        label: setting.label
    }
}
