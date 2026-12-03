pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// General page of Service Settings: the service's title, when it is held,
// and its tags (which group it in the Services window).
// The fields are ServiceGeneralState's drafts, kept on Save.
ScrollPage {
    id: page

    required property ServiceGeneralState dialog

    /// The cursor in the title: a new service is named first.
    function focusTitle() {
        titleField.focusInput()
    }

    PageHeader {
        width: page.columnWidth
        title: qsTr("General")
        text: qsTr("This page holds the service’s title, date and tags.")
    }

    GroupHeading {
        text: qsTr("Service")
    }
    GroupList {
        width: page.columnWidth

        SettingRow {
            label: qsTr("Title")
            DialogField {
                id: titleField
                implicitWidth: Style.fieldLongW
                text: page.dialog.draftName
                placeholder: qsTr("Service title")
                onEdited: function (v) { page.dialog.draftName = v }
            }
        }
        SettingRow {
            label: qsTr("Date")
            DateParts {
                namePrefix: "serviceDate"
                day: page.dialog.draftDay
                month: page.dialog.draftMonth
                year: page.dialog.draftYear
                onPartEdited: function (part, text) { page.dialog.setDatePart(part, text) }
            }
        }
        SettingRow {
            visible: page.dialog.dateTyped
            label: qsTr("Time")
            DialogField {
                implicitWidth: Style.fieldShortW
                text: page.dialog.draftTimeText
                placeholder: page.dialog.timeExample(11, 0)
                onEdited: function (v) { page.dialog.draftTimeText = v }
            }
        }
        SettingRow {
            label: qsTr("Tags")
            TagField {
                implicitWidth: Style.fieldLongW
                tags: page.dialog.draftTags
                placeholder: qsTr("Add tag…")
                onAdded: function (text) { page.dialog.addTag(text) }
                onRemoved: function (index) { page.dialog.removeTag(index) }
            }
        }
    }
}
