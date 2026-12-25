pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Stacks page of Settings: the stacks across the top as layers, one over the
// next as the screens show them (SettingsStackStage), in a well under the
// arrows that move the one picked, Delete and New; and below, the settings of
// the one picked (SettingsStackDetails). Its state and actions live on
// SettingsStacksState; the confirms are the dialog's.
ScrollPage {
    id: panel

    required property SettingsStacksState dialog
    /// ``dialog.show``, typed, so calls on it are checked.
    readonly property ShowConsole show: panel.dialog.show
    /// The show's stacks each have a Loop (a signage program's).
    readonly property bool loopsKept: !!panel.show && panel.show.stacks.loopsKept

    interactive: !stage.dragId.length
    stickyGutter: false

    /// What the page has left for the well with the rest of it in view.
    readonly property real _wellRoom: height - bleedTop - bleedBottom - header.implicitHeight
                                      - tools.height - gap.height - details.implicitHeight

    /// Move the stack picked ``step`` places (-1 forward, 1 back), keeping it
    /// in view.
    function moveShown(step) {
        const id = panel.dialog.shownStackId
        panel.dialog.moveStack(id, step)
        stage.show(id)
    }

    PageHeader {
        id: header
        width: panel.columnWidth
        title: qsTr("Stacks")
        text: qsTr("A higher stack shows over the ones beneath it. Drag a stack to move it.")
    }

    // Forward and back for the stack picked, then Delete and New, over the well.
    RowLayout {
        id: tools
        width: panel.columnWidth
        height: 14 + Style.controlH + 10
        spacing: 6

        AppButton {
            objectName: "stackMoveUp"
            hint: qsTr("Move forward")
            size: "control"
            iconSource: Icons.url("up", ink)
            enabled: panel.dialog.canMoveStack(panel.dialog.shownStackId, -1)
            onClicked: panel.moveShown(-1)
        }
        AppButton {
            objectName: "stackMoveDown"
            hint: qsTr("Move back")
            size: "control"
            iconSource: Icons.url("down", ink)
            enabled: panel.dialog.canMoveStack(panel.dialog.shownStackId, 1)
            onClicked: panel.moveShown(1)
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "stackDelete"
            hint: qsTr("Delete")
            size: "control"
            iconSource: Icons.url("trash", ink)
            enabled: panel.dialog.stackRows.length > 1 && panel.dialog.shownStackId.length > 0
            onClicked: panel.dialog.beginDeleteStack(panel.dialog.shownStackId)
        }
        AppButton {
            objectName: "stackNew"
            size: "control"
            primary: true
            label: qsTr("New")
            iconSource: Icons.url("plus", ink)
            enabled: !!panel.show
            onClicked: {
                if (panel.dialog.addNewStack())
                    details.editName()
            }
        }
    }
    ListWell {
        width: panel.columnWidth
        // All the page has room for, and more when that would hide some of
        // the stacks: then the page scrolls a little, and past ``most`` the
        // stacks do too.
        readonly property int most: 236
        height: Math.floor(Math.max(panel._wellRoom, Math.min(most, stage.wholeH + 2 * edge)))

        SettingsStackStage {
            id: stage
            Layout.fillWidth: true
            Layout.fillHeight: true
            dialog: panel.dialog
        }
    }

    Item {
        id: gap
        width: 1
        height: 14
    }
    SettingsStackDetails {
        id: details
        width: panel.columnWidth
        dialog: panel.dialog
        loopsKept: panel.loopsKept
    }
}
