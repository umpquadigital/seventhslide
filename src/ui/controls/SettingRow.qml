import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A GroupRow that is one FormRow: a setting's label, an optional hint under
// it, and its control (declared inside) at the right edge. Every grouped row
// that is just a label and its control is one (tools/setting_rows.py).
//
//   GroupList { SettingRow { label: qsTr("Name"); DialogField { width: ... } } }
GroupRow {
    id: setting

    required property string label
    /// A quiet line under the label; none when empty.
    property alias hint: form.hint
    /// Hint ink: the default, or Style.textWarning for what needs fixing.
    property alias hintInk: form.hintInk
    default property alias control: form.control

    FormRow {
        id: form
        Layout.fillWidth: true
        label: setting.label
    }
}
