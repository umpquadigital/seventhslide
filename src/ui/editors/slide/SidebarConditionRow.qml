import QtQuick
import SeventhSlide

// One condition of a theme's element, a row of its well: the value it tests on
// the first line, how it is compared and with what on the second. "and" or "or"
// joins it to the one before. A press anywhere in it picks it, and so do the
// keys coming to one of its fields.
Item {
    id: row
    required property SlideThemeSession theme
    /// Its place among the element's conditions.
    required property int at
    /// ``{value, compare, to}``.
    required property var condition
    /// What the picker lists.
    required property var values
    /// One met is enough, so "or" joins them.
    required property bool any
    /// The one the well's tools work on.
    required property bool selected
    readonly property string rowLabel: qsTr("Condition %1").arg(row.at + 1)
    readonly property string compare: String(row.condition.compare)
    readonly property string to: String(row.condition.to)
    readonly property var tested: row.theme.conditionValue(String(row.condition.value), row.compare)
    readonly property bool readable: String(row.condition.value).length > 0
    readonly property bool withText: row._withText(row.compare)
    /// A number is stepped; one a theme has as other words is typed.
    readonly property bool stepped: !!row.tested.range && /^\d{1,6}$/.test(row.to)
    readonly property bool chosen: row.tested.choices.length > 0
    signal changed(var condition)
    signal pressed()

    function _withText(compare) {
        return !!row.tested.comparisons.find(option => option.value === compare)?.withText
    }
    /// Has the value it tests picked, as a press on its field does.
    function pickValue() {
        if (!valueField.open)
            valueField.clicked()
    }
    function _set(part) { row.changed(Object.assign({}, row.condition, part)) }

    readonly property bool _keysHere: {
        let at = row.Window.activeFocusItem
        while (at && at !== row)
            at = at.parent
        return at === row
    }
    on_KeysHereChanged: {
        if (row._keysHere)
            row.pressed()
    }

    width: parent ? parent.width : implicitWidth
    implicitHeight: face.y + face.height

    Text {
        id: joint
        visible: row.at > 0
        x: 6
        height: 16
        verticalAlignment: Text.AlignVCenter
        text: row.any ? qsTr("or") : qsTr("and")
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
    }
    Rectangle {
        id: face
        y: joint.visible ? joint.height : 0
        width: row.width
        height: lines.height + 12
        radius: Style.radiusSmall
        color: Style.panelRowBg(row.selected, hover.hovered)
        HoverHandler {
            id: hover
        }
    }

    Column {
        id: lines
        x: 6
        y: face.y + 6
        width: row.width - 12
        spacing: 4

        SearchOptionField {
            id: valueField
            objectName: "sideConditionValue"
            width: lines.width
            height: Style.btnCompactH
            rowsShown: 7
            searchName: qsTr("Search values")
            noMatchText: qsTr("No values match")
            accessibleName: qsTr("%1, value").arg(row.rowLabel)
            // One the picker does not have here is listed too, to be named.
            options: !row.readable || row.values.some(option => option.value === row.condition.value)
                     ? row.values
                     : row.values.concat([{ value: row.condition.value, label: row.tested.label }])
            value: row.condition.value
            emptyText: row.tested.label
            onPicked: value => {
                if (value !== row.condition.value)
                    row.changed(row.theme.newCondition(value))
            }
        }
        Row {
            id: second
            readonly property int compareW: 104
            visible: row.readable
            spacing: 4
            OptionField {
                objectName: "sideConditionCompare"
                width: row.withText ? second.compareW : lines.width
                height: Style.btnCompactH
                accessibleName: qsTr("%1, comparison").arg(row.rowLabel)
                options: row.tested.comparisons
                value: row.compare
                onPicked: compare => row._set({
                    compare: compare,
                    to: row._withText(compare) && !row.to.length ? row.tested.first : row.to
                })
            }
            NumberField {
                objectName: "sideConditionNumber"
                visible: row.withText && row.stepped
                compact: true
                fieldWidth: lines.width - second.compareW - 4
                accessibleName: qsTr("%1, compared with").arg(row.rowLabel)
                minValue: row.tested.range?.min ?? null
                maxValue: row.tested.range?.max ?? null
                value: row.stepped ? Number(row.to) : 0
                onCommit: n => row._set({ to: String(n) })
            }
            OptionField {
                objectName: "sideConditionChoice"
                visible: row.withText && row.chosen
                width: lines.width - second.compareW - 4
                height: Style.btnCompactH
                accessibleName: qsTr("%1, compared with").arg(row.rowLabel)
                options: row.tested.choices
                value: row.to
                emptyText: row.to
                onPicked: to => row._set({ to: to })
            }
            DialogField {
                objectName: "sideConditionText"
                visible: row.withText && !row.stepped && !row.chosen
                width: lines.width - second.compareW - 4
                height: Style.btnCompactH
                accessibleName: qsTr("%1, compared with").arg(row.rowLabel)
                placeholder: qsTr("Text")
                text: row.to
                onCommitted: to => {
                    if (to !== row.to)
                        row._set({ to: to })
                }
            }
        }
    }

    // Over the fields, which still get the press.
    Item {
        anchors.fill: face
        PointHandler {
            acceptedButtons: Qt.LeftButton
            onActiveChanged: {
                if (active)
                    row.pressed()
            }
        }
    }
}
