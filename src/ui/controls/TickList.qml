pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Rows to tick in a well, each ticked to begin with, under an "All" row that
// ticks them all or none: what an import brings. A row that cannot be
// ticked (``tickableOf``) is shown dimmed with its reason as its second line.
// ``chosen`` is the keys (``keyOf``) of the rows ticked; ``reset`` ticks every
// row again, for a new set of ``rows``. Each row shows ``titleOf``,
// ``subtitleOf`` in ``subtitleInkOf``, and at its right ``noteOf`` in words or
// ``pictureOf`` as a small picture.
//
//   TickList { rows: read; keyOf: r => r.row; tickableOf: r => r.importable;
//              titleOf: r => r.title; allLabel: qsTr("All songs") }
ColumnLayout {
    id: list

    property var rows: []
    property var keyOf: function (row) { return row.index }
    property var tickableOf: function (row) { return true }
    property var titleOf: function (row) { return "" }
    property var subtitleOf: function (row) { return "" }
    property var subtitleInkOf: function (row) { return Style.textCaption }
    property var noteOf: function (row) { return "" }
    property var pictureOf: function (row) { return "" }
    property string allLabel: ""
    /// Words at the "All" row's right: how many are ticked.
    property string countText: ""
    /// The "All" row shows from this many rows that can be ticked.
    property int allFrom: 1
    /// The well's height at most (0: what its rows take) and at least.
    property int maxListHeight: 0
    property int minListHeight: 0
    /// objectNames, for a dialog's tests: the "All" row's click, the list.
    property string allName: ""
    property string listName: ""

    /// The keys of the rows not ticked.
    property var unticked: ({})

    readonly property var tickable: list.rows.filter(r => list.ask(list.tickableOf, r))
    readonly property var chosen: list.tickable.filter(r => !list.unticked[list.ask(list.keyOf, r)])
                                                .map(r => list.ask(list.keyOf, r))

    /// What ``which`` (one of the ``…Of`` functions above) says of ``row``.
    function ask(which, row) {
        return which(row)
    }

    function reset() {
        list.unticked = ({})
    }

    function toggle(key) {
        const next = Object.assign({}, list.unticked)
        if (next[key])
            delete next[key]
        else
            next[key] = true
        list.unticked = next
    }

    function setAll(on) {
        const next = {}
        if (!on)
            list.tickable.forEach(r => { next[list.ask(list.keyOf, r)] = true })
        list.unticked = next
    }

    Layout.fillWidth: true
    Layout.fillHeight: true
    visible: list.rows.length > 0
    spacing: 8

    Item {
        id: allRow

        function clicked() {
            list.setAll(list.chosen.length !== list.tickable.length)
        }

        Accessible.role: Accessible.CheckBox
        Accessible.name: list.allLabel
        Accessible.description: list.countText
        Accessible.checkable: true
        Accessible.checked: allMark.checked
        Accessible.checkStateMixed: allMark.partial && !allMark.checked
        Accessible.focusable: allRow.activeFocusOnTab
        Accessible.onPressAction: allRow.clicked()
        Accessible.onToggleAction: allRow.clicked()
        activeFocusOnTab: Modals.tabReaches(allRow)
        Keys.forwardTo: [allRing]

        FocusRing {
            id: allRing
            anchors.margins: -2
            onPressed: allRow.clicked()
        }

        visible: list.tickable.length >= list.allFrom
        Layout.fillWidth: true
        Layout.preferredHeight: 20

        RowLayout {
            anchors.fill: parent
            spacing: 8

            CheckMark {
                id: allMark
                checked: list.chosen.length === list.tickable.length
                partial: list.chosen.length > 0
            }
            Text {
                text: list.allLabel
                color: Style.text
                font.pixelSize: Style.fontBody
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: text.length > 0
                text: list.countText
                color: Style.textCaption
                font.pixelSize: Style.fontSmall
            }
        }
        MouseArea {
            objectName: list.allName
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: allRow.clicked()
        }
    }

    ListWell {
        readonly property real rowsHeight: rowList.contentHeight + rowList.topMargin
                                           + rowList.bottomMargin + 2

        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: list.minListHeight
        Layout.preferredHeight: list.maxListHeight > 0 ? Math.min(rowsHeight, list.maxListHeight)
                                                       : rowsHeight

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            WellList {
                id: rowList
                objectName: list.listName
                model: list.rows

                delegate: PickRow {
                    id: tickRow
                    required property var modelData
                    readonly property bool tickable: list.ask(list.tickableOf, tickRow.modelData)
                    ticks: tickRow.tickable
                    ticked: tickRow.tickable && !list.unticked[list.ask(list.keyOf, tickRow.modelData)]
                    readonly property string picture: list.ask(list.pictureOf, tickRow.modelData)

                    title: list.ask(list.titleOf, tickRow.modelData)
                    subtitle: list.ask(list.subtitleOf, tickRow.modelData)
                    subtitleInk: list.ask(list.subtitleInkOf, tickRow.modelData)
                    dimmed: !tickRow.ticked
                    leading: CheckMark {
                        enabled: tickRow.tickable
                        checked: tickRow.ticked
                    }
                    trailing: [
                        Text {
                            visible: text.length > 0
                            text: list.ask(list.noteOf, tickRow.modelData)
                            color: Style.textCaption
                            font.pixelSize: Style.fontSmall
                            textFormat: Text.PlainText
                        },
                        Image {
                            visible: tickRow.picture.length > 0
                            source: tickRow.picture
                            sourceSize.height: 36
                            height: 36
                            width: 64
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                        }
                    ]
                    onClicked: {
                        if (tickRow.tickable)
                            list.toggle(list.ask(list.keyOf, tickRow.modelData))
                    }
                }
            }
        }
    }
}
