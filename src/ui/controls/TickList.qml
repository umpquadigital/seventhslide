pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Rows to tick in a well, each ticked to begin with: what an import brings. A
// row is ``{key, tickable, title, subtitle, subtitleInk, note, picture}``; the
// first three are required. One not ``tickable`` is shown dimmed, with its
// reason as its ``subtitle``; ``picture`` is a URL. ``chosen`` is the keys of
// the rows ticked.
//
//   TickList { title: qsTr("Songs")
//              rows: read.map(r => ({ key: r.row, tickable: r.importable, title: r.title })) }
ListWell {
    id: list

    property var rows: []
    property string title: ""

    /// The keys of the rows not ticked.
    property var unticked: new Set()

    readonly property var tickable: list.rows.filter(r => r.tickable)
    readonly property var chosen: list.tickable.map(r => r.key).filter(key => !list.unticked.has(key))

    function toggle(key) {
        const next = new Set(list.unticked)
        if (!next.delete(key))
            next.add(key)
        list.unticked = next
    }

    function setAll(on) {
        list.unticked = new Set(on ? [] : list.tickable.map(r => r.key))
    }

    readonly property string _count: qsTr("%1 of %2").arg(list.chosen.length).arg(list.rows.length)

    // What its rows take.
    Layout.preferredHeight: bar.implicitHeight + rowList.contentHeight + rowList.topMargin
                            + rowList.bottomMargin + 2 * list.edge
    visible: list.rows.length > 0

    WellPane {
        // The box that ticks them all is the well's bar.
        TableHeaderBar {
            id: bar

            Item {
                id: allRow

                function clicked() {
                    list.setAll(list.chosen.length !== list.tickable.length)
                }

                enabled: list.tickable.length > 0
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("All %1").arg(list.title)
                Accessible.description: list._count
                Accessible.checkable: true
                Accessible.checked: allMark.checked
                Accessible.checkStateMixed: allMark.partial && !allMark.checked
                Accessible.focusable: allRow.activeFocusOnTab
                Accessible.onPressAction: allRow.clicked()
                Accessible.onToggleAction: allRow.clicked()
                activeFocusOnTab: Modals.tabReaches(allRow)
                Keys.forwardTo: [allRing]
                Layout.fillWidth: true
                Layout.fillHeight: true

                FocusRing {
                    id: allRing
                    anchors.margins: 2
                    onPressed: allRow.clicked()
                }
                RowLayout {
                    anchors.fill: parent
                    // The box over the rows' own.
                    anchors.leftMargin: 16
                    anchors.rightMargin: 12
                    spacing: 8

                    CheckMark {
                        id: allMark
                        checked: list.tickable.length > 0 && list.chosen.length === list.tickable.length
                        partial: list.chosen.length > 0
                    }
                    Text {
                        Layout.fillWidth: true
                        text: list.title
                        color: Style.textSoft
                        font.pixelSize: Style.fontBody
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Text {
                        text: list._count
                        color: Style.textCaption
                        font.pixelSize: Style.fontSmall
                    }
                }
                MouseArea {
                    objectName: list.objectName + "All"
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: allRow.clicked()
                }
            }
        }

        WellList {
            id: rowList
            objectName: list.objectName + "List"
            model: list.rows
            stickyGutter: false

            delegate: PickRow {
                id: tickRow
                required property var modelData
                ticks: tickRow.modelData.tickable
                ticked: tickRow.ticks && !list.unticked.has(tickRow.modelData.key)

                title: tickRow.modelData.title
                subtitle: tickRow.modelData.subtitle ?? ""
                subtitleLines: 0
                subtitleInk: tickRow.modelData.subtitleInk ?? Style.textCaption
                dimmed: !tickRow.ticked
                leading: Row {
                    spacing: 10
                    CheckMark {
                        anchors.verticalCenter: parent.verticalCenter
                        enabled: tickRow.ticks
                        checked: tickRow.ticked
                    }
                    Image {
                        visible: !!tickRow.modelData.picture
                        source: tickRow.modelData.picture ?? ""
                        sourceSize.height: 48
                        height: 24
                        width: 43
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        opacity: tickRow.ticked ? 1 : Style.offOpacity
                    }
                }
                trailing: Text {
                    visible: text.length > 0
                    text: tickRow.modelData.note ?? ""
                    color: Style.textCaption
                    font.pixelSize: Style.fontSmall
                    textFormat: Text.PlainText
                }
                onClicked: {
                    if (tickRow.ticks)
                        list.toggle(tickRow.modelData.key)
                }
            }
        }
    }
}
