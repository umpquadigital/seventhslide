pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Rows to tick in a well, each ticked to begin with, under an "All" row that
// ticks them all or none: what an import brings. A row is
// ``{key, tickable, title, subtitle, subtitleInk, note, picture}``; the first
// three are required. A row that is not ``tickable`` is shown dimmed, with its
// reason as its ``subtitle``. ``note`` (words) or ``picture`` (a URL) shows
// small at its right. ``chosen`` is the keys of the rows ticked; ``reset``
// ticks every row again, for a new set of ``rows``.
//
//   TickList { rows: read.map(r => ({ key: r.row, tickable: r.importable, title: r.title }));
//              allLabel: qsTr("All songs") }
ColumnLayout {
    id: list

    property var rows: []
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

    readonly property var tickable: list.rows.filter(r => r.tickable)
    readonly property var chosen: list.tickable.map(r => r.key).filter(key => !list.unticked[key])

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
            list.tickable.forEach(r => { next[r.key] = true })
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
                    ticks: tickRow.modelData.tickable
                    ticked: tickRow.ticks && !list.unticked[tickRow.modelData.key]

                    title: tickRow.modelData.title
                    subtitle: tickRow.modelData.subtitle ?? ""
                    subtitleInk: tickRow.modelData.subtitleInk ?? Style.textCaption
                    dimmed: !tickRow.ticked
                    leading: CheckMark {
                        enabled: tickRow.ticks
                        checked: tickRow.ticked
                    }
                    trailing: [
                        Text {
                            visible: text.length > 0
                            text: tickRow.modelData.note ?? ""
                            color: Style.textCaption
                            font.pixelSize: Style.fontSmall
                            textFormat: Text.PlainText
                        },
                        Image {
                            visible: !!tickRow.modelData.picture
                            source: tickRow.modelData.picture ?? ""
                            sourceSize.height: 36
                            height: 36
                            width: 64
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                        }
                    ]
                    onClicked: {
                        if (tickRow.ticks)
                            list.toggle(tickRow.modelData.key)
                    }
                }
            }
        }
    }
}
