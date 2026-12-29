pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide
import "../../js/InSight.js" as InSight

// When a theme's element shows: on which slides, on what conditions, and
// whether it stays up on a blank.
SidebarSection {
    id: sec
    visible: sec.side.has && sec.dialog.isTextTheme
    sectionId: "slides"
    title: qsTr("Visibility")

    readonly property SlideThemeSession theme: sec.dialog.edit.theme
    /// The selected element's: ``{any, list}``.
    readonly property var conditions: sec.side.sel.conditions ?? ({ any: false, list: [] })
    readonly property var list: sec.conditions.list
    readonly property int count: sec.list.length
    /// The values the pickers list, read again as an element is selected: a
    /// songbook's are the library's songs'.
    readonly property var values: sec.visible
                                  ? sec.theme.conditionValues(sec.dialog.themeContext,
                                                              sec.dialog.session.library.songs.songbookNames())
                                  : []

    readonly property string elementId: String(sec.side.sel.id ?? "")
    /// The condition pressed last, and the one the tools work on: there is
    /// always one while there are any.
    property int _pressed: 0
    readonly property int picked: Math.min(sec._pressed, sec.count - 1)
    onElementIdChanged: sec._pressed = 0

    function _write(list, any) {
        sec.dialog.setProp("conditions", { any: any, list: list })
    }
    /// Another condition, on the first value there is, with the picker open for
    /// the one meant.
    function _add() {
        sec.dialog.fieldLeaveRequested()
        const at = sec.count
        sec._write(sec.list.concat([sec.theme.newCondition(sec.values[0].value)]), !!sec.conditions.any)
        if (sec.count <= at)
            return
        sec._pressed = at
        Qt.callLater(sec._showPicked)
    }
    function _showPicked() {
        const row = conditionRows.itemAt(sec.picked) as SidebarConditionRow
        if (!row)
            return
        rowColumn.forceLayout()
        InSight.bring(well)
        InSight.bring(row)
        row.pickValue()
    }
    function _removePicked() {
        // What is typed lands first, in the row it was typed in.
        sec.dialog.fieldLeaveRequested()
        const at = sec.picked
        sec._write(sec.list.filter((_, i) => i !== at), !!sec.conditions.any)
        sec._pressed = Math.max(0, Math.min(at, sec.count - 1))
    }

    SidebarChoiceRow {
        label: qsTr("Slides")
        controlName: "sideRule"
        dialog: sec.dialog
        prop: "rule"
        fieldWidth: 130
        options: [
            { value: "all", label: qsTr("Every slide") },
            { value: "first", label: qsTr("The first N") },
            { value: "last", label: qsTr("The last N") },
            { value: "except_first", label: qsTr("All but the first N") },
            { value: "except_last", label: qsTr("All but the last N") }
        ]
    }
    SidebarNumberRow {
        visible: String(sec.side.sel.rule) !== "all"
        label: qsTr("N")
        dialog: sec.dialog
        prop: "count"
    }
    SidebarRow {
        label: qsTr("Only when")
        SegmentedControl {
            objectName: "sideConditionsAny"
            enabled: sec.count > 1
            accessibleName: qsTr("Conditions to meet")
            options: [qsTr("All"), qsTr("Any")]
            current: sec.conditions.any ? 1 : 0
            onChosen: index => {
                sec.dialog.fieldLeaveRequested()
                sec._write(sec.list, index === 1)
            }
        }
    }
    SidebarRow {
        label: qsTr("Conditions")
        AppButton {
            objectName: "sideConditionRemove"
            anchors.verticalCenter: parent?.verticalCenter
            size: "compact"
            hint: qsTr("Remove condition")
            iconSource: Icons.url("trash", ink)
            enabled: sec.count > 0
            onClicked: sec._removePicked()
        }
        AppButton {
            objectName: "sideConditionAdd"
            anchors.verticalCenter: parent?.verticalCenter
            size: "compact"
            hint: qsTr("Add condition")
            iconSource: Icons.url("plus", ink)
            // Not beside one that cannot be read: it is mended or removed first.
            enabled: sec.values.length > 0 && sec.count < sec.theme.maxConditions
                     && sec.list.every(condition => String(condition.value).length > 0)
            onClicked: sec._add()
        }
    }
    // The conditions' well, from edge to edge of the section.
    Rectangle {
        id: well
        width: parent.width
        implicitHeight: sec.count > 0 ? rowColumn.height + 2 * Style.wellPad : 34
        color: Style.wellBg

        EdgeRule { atTop: true }
        Text {
            visible: sec.count === 0
            anchors.centerIn: parent
            text: qsTr("No conditions")
            color: Style.textCaption
            font.pixelSize: Style.fontBody
        }
        Column {
            id: rowColumn
            x: Style.wellPad
            y: Style.wellPad
            width: parent.width - 2 * Style.wellPad
            // By number, so a change to one does not remake them all.
            Repeater {
                id: conditionRows
                model: sec.count
                delegate: SidebarConditionRow {
                    id: line
                    required property int index
                    objectName: "sideCondition"
                    theme: sec.theme
                    at: line.index
                    condition: sec.list[line.index] ?? { value: "", compare: "is", to: "" }
                    values: sec.values
                    any: !!sec.conditions.any
                    selected: line.index === sec.picked
                    onPressed: sec._pressed = line.index
                    onChanged: condition => sec._write(
                        sec.list.map((kept, i) => i === line.index ? condition : kept),
                        !!sec.conditions.any)
                }
            }
        }
    }
    SidebarToggleRow {
        visible: sec.dialog.selSupports("ignore_blank")
        label: qsTr("Ignore Blank")
        controlName: "sideIgnoreBlank"
        dialog: sec.dialog
        prop: "ignore_blank"
    }
}
