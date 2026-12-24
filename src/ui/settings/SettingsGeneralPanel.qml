pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// General page of Settings: the organization's name and CCLI licence, the
// theme priority order, whether Blank hides background themes, whether videos
// play when sent live, the Library panel's tabs and the sound device Listen
// plays on. The priorities are a table in a dark well, Order and Name (each
// with its glyph), as Stacks is, the one picked moved by the arrows on its
// heading; the tabs are rows dragged by their glyphs. Its state lives on
// SettingsGeneralState; the drag ghost is the dialog's, drawn above the page.
ScrollPage {
    id: panel

    required property SettingsGeneralState dialog

    interactive: !panel.dialog.tabDrag.active

    PageHeader {
        width: panel.columnWidth
        title: qsTr("General")
        text: qsTr("Set your organization’s name and CCLI number here. You can also choose which "
                   + "theme wins when more than one applies, and which library tabs this computer "
                   + "shows. Listen, the Audio Mixer’s headphones button, plays on the sound "
                   + "device you choose.")
    }

    GroupHeading {
        text: qsTr("Organization")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Organization name")
            DialogField {
                implicitWidth: Style.fieldLongW
                text: panel.dialog.organizationName
                placeholder: qsTr("Riverside Community")
                onEdited: function (v) { panel.dialog.organizationName = v }
            }
        }
        SettingRow {
            label: qsTr("CCLI license number")
            DialogField {
                implicitWidth: Style.fieldMediumW
                text: panel.dialog.ccli
                placeholder: qsTr("123456")
                onEdited: function (v) { panel.dialog.ccli = v }
            }
        }
    }

    // Up and Down for the priority picked, on its heading.
    GroupHeading {
        text: qsTr("Theme priority")
        tools: [
            AppButton {
                objectName: "priorityMoveUp"
                hint: qsTr("Move up")
                size: "control"
                iconSource: Icons.url("up", ink)
                enabled: panel.dialog.canMovePriority(-1)
                onClicked: panel.dialog.movePriority(-1)
            },
            AppButton {
                objectName: "priorityMoveDown"
                hint: qsTr("Move down")
                size: "control"
                iconSource: Icons.url("down", ink)
                enabled: panel.dialog.canMovePriority(1)
                onClicked: panel.dialog.movePriority(1)
            }
        ]
    }
    ListWell {
        width: panel.columnWidth
        // Every row in view: the bar, the rows, the list's margins and the
        // well's outline.
        height: 30 + prioList.topMargin + prioList.bottomMargin
                + panel.dialog.priority.length * Style.groupRowH
                + Math.max(0, panel.dialog.priority.length - 1) * prioList.spacing + 2

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            TableHeaderBar {
                // The places' column; the rows' inset from the well's edge
                // with it, so the grooves line up.
                TableColumnHead {
                    Layout.preferredWidth: Style.orderColumnW + prioList.leftMargin
                    label: qsTr("Order")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Name")
                }
            }

            WellList {
                id: prioList
                Layout.rightMargin: 0
                rightMargin: Style.wellPad
                interactive: false
                model: panel.dialog.priority

                delegate: TableRow {
                    id: prioRow
                    required property int index
                    required property string modelData

                    implicitHeight: Style.groupRowH
                    selected: prioRow.index === panel.dialog.shownPriorityIndex
                    onClicked: panel.dialog.selectedPriority = prioRow.modelData

                    // Its place, 1 the highest.
                    TableTextCell {
                        Layout.preferredWidth: Style.orderColumnW
                        text: qsTr("#%1").arg(prioRow.index + 1)
                        ink: Style.textSoft
                        centered: true
                    }
                    TableGroove {}
                    // Its glyph, under the Name heading with its name.
                    Image {
                        Layout.leftMargin: 10
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        source: Icons.url(panel.dialog.priorityIcons[prioRow.modelData],
                                          Style.textSoft, 2)
                        sourceSize: Qt.size(16, 16)
                    }
                    TableTextCell {
                        Layout.fillWidth: true
                        leftInset: 8
                        text: panel.dialog.priorityLabels[prioRow.modelData] || prioRow.modelData
                        ink: Style.textBright
                        bold: true
                    }
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Live control")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Blank hides background themes")
            ToggleSwitch {
                objectName: "settingsBlankBackgrounds"
                checked: panel.dialog.blankBackgrounds
                onToggled: panel.dialog.blankBackgrounds = !panel.dialog.blankBackgrounds
            }
        }
        SettingRow {
            label: qsTr("Autoplay videos when sent live")
            ToggleSwitch {
                objectName: "settingsAutoplayVideos"
                checked: panel.dialog.autoplayVideos
                onToggled: panel.dialog.autoplayVideos = !panel.dialog.autoplayVideos
            }
        }
    }

    GroupHeading {
        text: qsTr("Sound")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Listen plays on")
            OptionField {
                objectName: "listenDevice"
                implicitWidth: Style.fieldLongW
                options: panel.dialog.listenOptions
                value: panel.dialog.listenChoice
                onPicked: function (v) { panel.dialog.pickListen(v) }
            }
        }
    }

    GroupHeading {
        text: qsTr("Library tabs")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Tabs shown at once")
            OptionField {
                objectName: "libraryTabsShown"
                implicitWidth: Style.fieldShortW
                options: panel.dialog.tabsShownOptions
                value: panel.dialog.tabsShown
                onPicked: function (v) { panel.dialog.tabsShown = v }
            }
        }
    }

    // The rows are a list of their own, as the drag counts from its top; a gap
    // keeps it from the option above.
    Item {
        width: panel.columnWidth
        height: 10
    }
    GroupList {
        id: tabList
        width: panel.columnWidth

        Repeater {
            model: panel.dialog.tabOrder
            delegate: GroupRow {
                id: tabRow
                objectName: "libraryTabRow"
                required property int index
                required property string modelData
                readonly property var type: ContentTypes.ofTab(tabRow.modelData)
                readonly property string labelText: tabRow.type ? tabRow.type.label : tabRow.modelData
                readonly property string iconText: tabRow.type ? tabRow.type.icon : ""
                readonly property bool shown: panel.dialog.tabShown(tabRow.modelData)
                readonly property var drag: panel.dialog.tabDrag

                lifted: tabRow.drag.active && tabRow.drag.from === tabRow.index
                dropAbove: tabRow.drag.active && tabRow.drag.insertBefore === tabRow.index
                dropBelow: tabRow.drag.active && tabRow.index === panel.dialog.tabOrder.length - 1
                           && tabRow.drag.insertBefore === panel.dialog.tabOrder.length

                HandleTile {
                    objectName: "libraryTabHandle"
                    iconSource: Icons.url(tabRow.iconText, tabRow.shown ? Style.textSoft
                                                                        : Style.textMuted, 2)
                    draggable: true
                    ReorderMouseArea {
                        anchors.fill: parent
                        reorder: tabRow.drag
                        rows: tabList.column
                        index: tabRow.index
                        label: tabRow.labelText
                        icon: Icons.url(tabRow.iconText, Style.textSoft, 2)
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: tabRow.labelText
                    color: tabRow.shown ? Style.textBright : Style.textMuted
                    font.pixelSize: Style.fontBody
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                // The last tab showing stays on.
                ToggleSwitch {
                    objectName: "libraryTabToggle"
                    accessibleName: tabRow.labelText
                    checked: tabRow.shown
                    enabled: panel.dialog.tabToggleable(tabRow.modelData)
                    onToggled: panel.dialog.toggleTab(tabRow.modelData)
                }
            }
        }
    }
}
