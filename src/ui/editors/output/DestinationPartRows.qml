pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide
import "../../js/InSight.js" as InSight
import "../../js/RowLabels.js" as RowLabels

// The part of its output a destination shows, as rows of its Format group: all
// of it, a square of a grid (an LED wall's tile, one of several projectors) or
// a part placed by hand, with a map of it (DestinationPartMap). Each
// destination has a grid of its own. Lengths are in the output's pixels, or
// percent where its size is not known: a machine's, or while General has none.
Column {
    id: rows

    required property OutputDestinationsState dialog
    required property var dest
    /// The width the panel gives each control.
    property real controlW: Style.fieldMediumW

    readonly property var part: rows.dest?.part ?? null
    readonly property string shows: rows.part?.shows ?? "all"
    readonly property bool inPixels: rows.dialog.local && rows.dialog.canvasW > 0 && rows.dialog.canvasH > 0
    readonly property real unitsAcross: rows.inPixels ? rows.dialog.canvasW : 100
    readonly property real unitsDown: rows.inPixels ? rows.dialog.canvasH : 100

    function change(changes) {
        if (rows.dest)
            rows.dialog.change(() => rows.dialog.editor.setPart(rows.dest.id, changes))
    }

    SettingRow {
        // Size and Frame rate are over it, where there are any.
        ruled: !!rows.dest?.sizable
        label: qsTr("Shows")
        OptionField {
            width: rows.controlW
            options: [
                { value: "all", label: qsTr("All of the output") },
                { value: "grid", label: qsTr("Part of a grid") },
                { value: "custom", label: qsTr("Custom part") }
            ]
            value: rows.shows
            onPicked: function (value) {
                rows.change({ shows: value })
                if (value === "all")
                    return
                // What it adds is under the fold.
                rows.forceLayout()
                InSight.bring(mapPlace)
            }
        }
    }

    // ---- A square of a grid ----
    SettingRow {
        visible: rows.shows === "grid"
        label: qsTr("Grid")
        Row {
            spacing: 10
            Count { key: "columns"; word: qsTr("across") }
            Count { key: "rows"; word: qsTr("down") }
        }
    }
    // Only where there is a neighbour to overlap.
    SettingRow {
        visible: rows.shows === "grid" && (rows.part.columns > 1 || rows.part.rows > 1)
        label: qsTr("Overlap")
        Row {
            spacing: 10
            Length {
                visible: rows.part?.columns > 1
                key: "overlapX"
                limit: rows.part?.maxOverlapX ?? 0
                units: rows.unitsAcross
                word: qsTr("across")
            }
            Length {
                visible: rows.part?.rows > 1
                key: "overlapY"
                limit: rows.part?.maxOverlapY ?? 0
                units: rows.unitsDown
                word: qsTr("down")
            }
        }
    }
    SettingRow {
        visible: rows.shows === "grid" && (rows.part.overlapX > 0 || rows.part.overlapY > 0)
        label: qsTr("Soft edges")
        hint: qsTr("Fades the overlap to an even brightness")
        ToggleSwitch {
            checked: !!rows.part?.softEdges
            onToggled: rows.change({ softEdges: !rows.part.softEdges })
        }
    }

    // ---- A part placed by hand ----
    SettingRow {
        visible: rows.shows === "custom"
        label: qsTr("Part size")
        Row {
            spacing: 10
            Length { key: "width"; least: 1; units: rows.unitsAcross; word: qsTr("wide") }
            Length { key: "height"; least: 1; units: rows.unitsDown; word: qsTr("tall") }
        }
    }
    SettingRow {
        visible: rows.shows === "custom"
        label: qsTr("Starts at")
        Row {
            spacing: 10
            Length { key: "x"; units: rows.unitsAcross; word: qsTr("across") }
            Length { key: "y"; units: rows.unitsDown; word: qsTr("down") }
        }
    }
    SettingRow {
        visible: rows.shows === "custom"
        label: qsTr("Soft edges")
        Grid {
            columns: 2
            columnSpacing: 10
            rowSpacing: 6
            Length { key: "softLeft"; units: rows.unitsAcross; word: qsTr("left") }
            Length { key: "softRight"; units: rows.unitsAcross; word: qsTr("right") }
            Length { key: "softTop"; units: rows.unitsDown; word: qsTr("top") }
            Length { key: "softBottom"; units: rows.unitsDown; word: qsTr("bottom") }
        }
    }

    Item {
        id: mapPlace
        visible: rows.shows !== "all"
        width: rows.width
        height: map.height + 24 + (barsNote.visible ? barsNote.height : 0)

        EdgeRule { atTop: true }
        DestinationPartMap {
            id: map
            objectName: "partMap"
            x: 12
            y: 12
            width: rows.width - 24
            height: implicitHeight
            part: rows.part
            // Most outputs are 16:9.
            shape: rows.inPixels ? rows.dialog.canvasW / rows.dialog.canvasH : 16 / 9
            onPicked: function (column, row) { rows.change({ column: column, row: row }) }
        }
        Text {
            id: barsNote
            objectName: "partBars"
            visible: text.length > 0
            x: 12
            y: map.y + map.height
            width: map.width
            topPadding: 8
            text: rows.dialog.destPartBarsText(rows.dest)
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            color: Style.textWarning
            font.pixelSize: Style.fontSmall
        }
    }

    /// A number of the part's, and a word after it.
    component Figure: Row {
        id: figure
        /// Its name in the part.
        required property string key
        property alias word: wordText.text
        property alias fieldWidth: number.fieldWidth
        property alias unit: number.unit
        property alias isFloat: number.isFloat
        property alias step: number.step
        property alias least: number.minValue
        property alias most: number.maxValue
        property alias value: number.value
        signal entered(real n)
        spacing: 5

        NumberField {
            id: number
            objectName: "part-" + figure.key
            accessibleName: RowLabels.of(number) + " " + figure.word
            compact: true
            height: Style.controlH
            tabFocus: true
            onCommit: function (n) { figure.entered(n) }
        }
        Text {
            id: wordText
            anchors.verticalCenter: parent.verticalCenter
            color: Style.textCaption
            font.pixelSize: Style.fontSmall
        }
    }
    component Count: Figure {
        id: count
        fieldWidth: 50
        least: 1
        most: rows.dialog.editor?.maxGridSide ?? 1
        value: rows.part?.[count.key] ?? 1
        onEntered: function (n) { rows.change({ [count.key]: n }) }
    }
    /// One along an axis of the output ``units`` long, kept as a fraction of it.
    component Length: Figure {
        id: length
        required property real units
        /// The most it can be, as a fraction.
        property real limit: 1

        fieldWidth: 78
        unit: rows.inPixels ? qsTr("px") : qsTr("%")
        isFloat: !rows.inPixels
        step: rows.inPixels ? 10 : 1
        least: 0
        most: rows.inPixels ? Math.floor(length.limit * length.units) : length.limit * length.units
        value: {
            const n = (rows.part?.[length.key] ?? 0) * length.units
            return rows.inPixels ? Math.round(n) : n
        }
        onEntered: function (n) { rows.change({ [length.key]: n / length.units }) }
    }
}
