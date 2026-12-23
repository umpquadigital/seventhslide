pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The Timers panel: a tab for the open service's timers (after how long until
// it starts, or since it did) and one for the library's own. The buttons under
// the tabs work the timer picked in the list, and a double click on a row
// starts or pauses that one. Its ring fills as it counts. What is done to a
// timer is on the outputs at once. How the timers run is this computer's; they
// are made and set in Service Settings and Settings, which the gear opens. The
// panel's frame and title are DockPanel's.
Rectangle {
    id: root
    color: Style.panelBg

    required property SessionFacade session
    /// The open service's timers, or the library's own, are wanted for editing.
    signal serviceTimersRequested()
    signal globalTimersRequested()

    readonly property TimersController timers: root.session ? root.session.timers : null
    readonly property bool globalTab: !!root.timers && root.timers.shownTab === "global"
    readonly property TimerListModel shownList: !root.timers ? null
        : root.globalTab ? root.timers.globalList : root.timers.serviceList
    /// The timer the buttons work (TimerListModel.picked); null for none.
    readonly property var picked: root.shownList && root.shownList.picked.uid ? root.shownList.picked : null

    // The times run only while they are seen.
    Binding {
        target: root.timers
        property: "listed"
        value: root.visible
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        PanelTabStrip {
            objectName: "timerTabs"
            Layout.fillWidth: true
            titles: [qsTr("Service"), qsTr("Global")]
            currentIndex: root.globalTab ? 1 : 0
            onTabClicked: index => {
                if (root.timers)
                    root.timers.shownTab = index === 1 ? "global" : "service"
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Style.border
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 8
            spacing: 5
            IconToolButton {
                objectName: "timerReset"
                size: "control"
                strokeWidth: 2
                icon: "reset"
                hint: qsTr("Reset")
                enabled: !!root.picked && root.picked.started
                onClicked: root.timers.resetTimer(root.picked.uid)
            }
            IconToolButton {
                objectName: "timerSettings"
                size: "control"
                strokeWidth: 2
                icon: "settings"
                hint: root.globalTab ? qsTr("Global timers") : qsTr("Service timers")
                enabled: root.globalTab || (!!root.timers && root.timers.serviceOpen)
                onClicked: root.globalTab ? root.globalTimersRequested() : root.serviceTimersRequested()
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "timerStart"
                // As wide whichever it says.
                minWidth: 84
                size: "control"
                primary: true
                enabled: !!root.picked && root.picked.worked
                label: root.picked && root.picked.running ? qsTr("Pause") : qsTr("Start")
                iconSource: Icons.url(root.picked && root.picked.running ? "pause" : "play", ink)
                onClicked: root.timers.startOrPause(root.picked.uid)
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Style.wellEdge
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Style.wellBg

            WellList {
                id: list
                anchors.fill: parent
                anchors.rightMargin: Style.scrollGap
                model: root.shownList

                EmptyListNote {
                    parent: list
                    x: 10
                    width: Math.max(0, list.width - 20)
                    topPadding: 24
                    visible: list.count === 0
                    title: root.globalTab || (root.timers && root.timers.serviceOpen) ? qsTr("No timers yet")
                                                                                      : qsTr("No service open")
                }

                delegate: TableRow {
                    id: row
                    required property string uid
                    required property string name
                    required property string time
                    required property real progress
                    required property bool running
                    required property bool worked

                    objectName: "timerRow"
                    accessibleName: row.name
                    selected: !!root.picked && root.picked.uid === row.uid
                    onClicked: root.shownList.pick(row.uid)
                    onDoubleClicked: root.timers.startOrPause(row.uid)

                    ProgressRing {
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        value: row.progress
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.name
                        color: Style.textBright
                        font.pixelSize: Style.fontBody
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                    }
                    Text {
                        objectName: "timerTime"
                        Layout.leftMargin: 8
                        Layout.rightMargin: 10
                        text: row.time
                        color: row.running || !row.worked ? Style.textStrong : Style.textSoft
                        font.pixelSize: Style.fontUi
                        font.weight: Font.DemiBold
                        // Digits of one width: the time does not shift as it runs.
                        font.features: { "tnum": 1 }
                    }
                }
            }
        }
    }
}
