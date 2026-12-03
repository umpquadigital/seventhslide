pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide
import "../js/DateText.js" as DateText

// A date typed in day, month and year fields of their own, in the locale's
// order (en_US: MM / DD / YYYY). A full field, or a separator typed ("/",
// ".", "-", a space), moves on to the next, which is selected so typing
// replaces it; so is a field clicked into. Its owner keeps the parts as
// typed (``day``, ``month``, ``year``), and is told of each edit
// (``partEdited``); a part is written out in full once left (4 becomes 04,
// 26 becomes 2026). DateText.dateOf reads the date they make.
Row {
    id: row
    spacing: 6

    property string day: ""
    property string month: ""
    property string year: ""
    /// Each field's objectName is this and its part: "D", "M" or "Y".
    property string namePrefix: ""
    /// The order of the fields, "MDY", "DMY" or "YMD", and what shows
    /// between them: the app's locale's short date.
    readonly property string order: DateText.orderOf(Qt.locale().dateFormat(Locale.ShortFormat))
    readonly property string separator: DateText.separatorOf(Qt.locale().dateFormat(Locale.ShortFormat))

    /// Part ``part`` ("D", "M" or "Y") is now ``text``.
    signal partEdited(string part, string text)

    /// The fields, in the order shown.
    property var fields: []
    /// True while focusPart moves the caret, which selects at once.
    property bool _moving: false

    /// Part ``part`` as typed.
    function partText(part) {
        return part === "D" ? row.day : part === "M" ? row.month : row.year
    }

    /// Into field ``index``, all of it selected; none past the last.
    function focusPart(index) {
        const next = row.fields[index]
        if (!next)
            return
        row._moving = true
        next.focusInput()
        row._moving = false
        next.selectAll()
    }

    Repeater {
        model: row.order.split("")
        delegate: Row {
            id: part
            required property string modelData
            required property int index
            readonly property bool isYear: part.modelData === "Y"
            spacing: 6

            Text {
                visible: part.index > 0
                anchors.verticalCenter: parent.verticalCenter
                text: row.separator
                color: Style.textCaption
                font.pixelSize: Style.fontBody
            }
            DialogField {
                id: partField
                objectName: row.namePrefix + part.modelData
                width: part.isYear ? 60 : 44
                maximumLength: part.isYear ? 4 : 2
                validator: RegularExpressionValidator { regularExpression: /\d*/ }
                inputMethodHints: Qt.ImhDigitsOnly
                nextKeys: "/.-, " + row.separator
                placeholder: part.modelData === "D" ? qsTr("DD")
                           : part.modelData === "M" ? qsTr("MM") : qsTr("YYYY")
                text: row.partText(part.modelData)
                Component.onCompleted: row.fields[part.index] = partField
                onEdited: function (v) {
                    row.partEdited(part.modelData, v)
                    if (v.length === partField.maximumLength)
                        row.focusPart(part.index + 1)
                }
                // 4/3/2026 typed straight through: "/" ends the 4.
                onNextTyped: {
                    if (row.partText(part.modelData).length)
                        row.focusPart(part.index + 1)
                }
                // Clicked or tabbed into: selected once the click has placed
                // the caret, unless something was typed first (it would
                // select that digit, and the next replace it). Not when moved
                // to, which selects at once.
                onInputFocusedChanged: {
                    if (!partField.inputFocused || row._moving)
                        return
                    const held = partField.text
                    Qt.callLater(function () {
                        if (partField.inputFocused && partField.text === held)
                            partField.selectAll()
                    })
                }
                onCommitted: function (v) {
                    row.partEdited(part.modelData, DateText.tidyPart(part.modelData, v))
                }
            }
        }
    }
}
