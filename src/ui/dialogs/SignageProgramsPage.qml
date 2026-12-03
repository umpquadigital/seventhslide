pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The Signage page of Configure Programs: the library's signage programs in a
// dark well, in the order they were made, each with a thumbnail of its first
// slide, how many items its schedule holds, its time zone, and a check when a
// machine was last sent it (In Use). Over the well, the search, then
// Settings, Duplicate, Delete, Send and New for the one picked: Settings (and
// New, for the program it makes) opens Program Settings on it, over this
// window; Send drops down the library's signage machines, and the one picked
// opens Send (SendProgramDialog) on it. Double-click a program (or Open, or Enter) to open it: it becomes
// the show this window's owner works, while the library plays on. On a
// library this computer only views, programs are listed and opened, and
// nothing about them changes. The machines themselves, and their
// destinations, are in Settings › Signage.
ColumnLayout {
    id: page
    spacing: 14

    required property SessionFacade session
    readonly property ProgramsController programs: page.session ? page.session.programs : null
    readonly property SignageMachinesController machines: page.session ? page.session.signageMachines : null
    /// Programs may be sent from here: this computer edits the library.
    readonly property bool canSend: page.editable && !!page.machines && page.machines.all.length > 0

    /// The search: the programs listed are those whose names have its words.
    property string search: ""
    readonly property bool searching: page.search.trim().length > 0
    readonly property var shownPrograms: page.programs
                                         ? page.programs.all.filter(p => SearchText.matches(String(p.name),
                                                                                            page.search))
                                         : []
    /// The programs a machine was last sent, by id: those it plays, or will
    /// once it hears.
    readonly property var inUseIds: {
        const ids = new Set()
        for (const m of page.machines ? page.machines.all : []) {
            if (m.sent && !m.sent.stop && !m.sent.gone)
                ids.add(m.sent.programId)
        }
        return ids
    }

    property var selectedId: -1
    /// The program picked, while the search lists it.
    readonly property var selected: page.shownPrograms.find(p => p.id === page.selectedId) || null
    readonly property bool canOpen: page.selected !== null
    readonly property bool editable: !!page.programs && page.programs.editable
    /// The Time zone and In Use columns' widths.
    readonly property int zoneW: 170
    readonly property int inUseW: 64
    /// The thumbnails' size, as the Services page's; and the window's count
    /// of times it showed, which reads every thumbnail, and the list with
    /// each program's item count, again (for a page not on screen, once it
    /// is).
    property int thumbW: 64
    property int thumbH: 36
    property int showing: 0
    onShowingChanged: page.refresh()
    onVisibleChanged: page.refresh()
    Component.onCompleted: {
        page.refresh()
        page.reset()
    }

    /// Program Settings is asked for on ``programId``; for a new program,
    /// with the cursor in its name.
    signal settingsAsked(var programId, bool isNew)
    /// A program was opened: the window's work is done.
    signal opened()
    signal reported(string error)
    signal deleteAsked(var programId, string message)
    /// Send of the program picked is asked for, to ``machine`` (as
    /// ``SignageMachinesController.all`` lists it, its id).
    signal sendAsked(var programId, string programName, string machine)

    function refresh() {
        if (!page.visible)
            return
        if (page.programs)
            page.programs.refresh()
        if (page.machines)
            page.machines.refresh()
    }
    /// As the window opens: every program, the open one picked.
    function reset() {
        page.search = ""
        page.selectedId = page.session ? page.session.openProgramId : -1
        page.showSelected()
    }
    /// The program picked, scrolled to.
    function showSelected() {
        const at = page.shownPrograms.findIndex(p => p.id === page.selectedId)
        if (at >= 0)
            Qt.callLater(programList.positionViewAtIndex, at, ListView.Contain)
    }
    function openProgram(id) {
        if (!page.session)
            return
        const err = page.session.openProgram(id)
        page.reported(err)
        if (err.length === 0)
            page.opened()
    }
    function openSelected() {
        if (page.canOpen)
            page.openProgram(page.selectedId)
    }
    /// A new program, listed: the search is cleared for it.
    function createProgram() {
        page.search = ""
        const made = page.programs.createProgram(qsTr("New program"))
        if (made.error) {
            page.reported(made.error)
            return
        }
        page.reported("")
        page.selectedId = made.id
        page.showSelected()
        page.settingsAsked(made.id, true)
    }
    function duplicateSelected() {
        const made = page.programs.duplicateProgram(page.selectedId)
        page.reported(made.error || "")
        if (made.error)
            return
        page.selectedId = made.id
        page.showSelected()
    }
    function beginDelete() {
        if (!page.selected)
            return
        const open = page.session.openProgramId === page.selectedId
        page.deleteAsked(page.selectedId,
                         open ? qsTr("“%1” is open. It closes, and it and its schedule are "
                                     + "deleted from this library on every computer.")
                                    .arg(page.selected.name)
                              : qsTr("“%1” and its schedule are deleted from this library on "
                                     + "every computer.").arg(page.selected.name))
    }
    function performDelete(id) {
        page.reported(page.programs.deleteProgram(id))
        if (page.selectedId === id)
            page.selectedId = -1
    }

    PageHeader {
        Layout.fillWidth: true
        title: qsTr("Signage Programs")
        text: qsTr("Programs play on their own outputs from a schedule, on signage machines. "
                   + "Open one to set up its outputs, stacks and themes while the library keeps "
                   + "playing.")
    }

    // The search, and Settings, Duplicate, Delete, Send and New, over the well.
    RowLayout {
        Layout.fillWidth: true
        spacing: 6

        SearchField {
            id: searchField
            objectName: "programSearchField"
            Layout.preferredWidth: Style.fieldLongW
            placeholder: qsTr("Search programs")
            text: page.search
            onTextChanged: page.search = text
            onEscaped: searchField.blur()
        }
        Text {
            visible: !!page.programs && !page.editable && !!page.session && page.session.ready
            Layout.leftMargin: 6
            text: qsTr("This library is view only on this computer.")
            color: Style.textCaption
            font.pixelSize: Style.fontSmall
        }
        Item { Layout.fillWidth: true }
        AppButton {
            objectName: "programSettingsButton"
            size: "control"
            Accessible.name: qsTr("Settings")
            iconSource: Icons.url("settings", ink)
            enabled: page.selected !== null && page.editable
            onClicked: page.settingsAsked(page.selectedId, false)
        }
        AppButton {
            objectName: "programDuplicateButton"
            size: "control"
            Accessible.name: qsTr("Duplicate")
            iconSource: Icons.url("copy", ink)
            enabled: page.selected !== null && page.editable
            onClicked: page.duplicateSelected()
        }
        AppButton {
            objectName: "programDeleteButton"
            size: "control"
            Accessible.name: qsTr("Delete")
            iconSource: Icons.url("trash", ink)
            enabled: page.selected !== null && page.editable
            onClicked: page.beginDelete()
        }
        AppButton {
            id: sendButton
            objectName: "programSendButton"
            size: "control"
            Accessible.name: qsTr("Send")
            iconSource: Icons.url("sendTo", ink)
            visible: page.editable
            enabled: page.selected !== null && page.canSend
            toggled: sendMenu.visible
            onClicked: sendMenu.visible ? sendMenu.close() : sendMenu.openAt()

            // The library's machines, those connected here first.
            AppMenu {
                id: sendMenu
                objectName: "programSendMenu"
                anchorItem: sendButton
                alignRight: true
                minWidth: 240

                Repeater {
                    model: page.machines ? page.machines.all.filter(m => m.found)
                                               .concat(page.machines.all.filter(m => !m.found))
                                         : []
                    delegate: MenuItemRow {
                        required property var modelData
                        icon: "display"
                        label: String(modelData.name)
                        detail: modelData.found ? qsTr("Connected") : qsTr("Not connected: it gets it later")
                        onTriggered: {
                            sendMenu.close()
                            page.sendAsked(page.selectedId, String(page.selected.name), modelData.machine)
                        }
                    }
                }
            }
        }
        AppButton {
            objectName: "programNewButton"
            size: "control"
            primary: true
            label: qsTr("New")
            iconSource: Icons.url("plus", ink)
            enabled: page.editable
            onClicked: page.createProgram()
        }
    }

    ListWell {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.topMargin: -4

        WellPane {
            Layout.fillWidth: true
            Layout.fillHeight: true
            showHeader: false

            TableHeaderBar {
                rightInset: Style.scrollGutter(programList)
                // The thumbnails' column, with the rows' inset.
                TableColumnHead {
                    Layout.preferredWidth: page.thumbW + 16 + programList.leftMargin
                    label: qsTr("Preview")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.fillWidth: true
                    label: qsTr("Name")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: page.zoneW
                    label: qsTr("Time zone")
                }
                TableGroove {}
                TableColumnHead {
                    Layout.preferredWidth: page.inUseW + 6
                    label: qsTr("In Use")
                }
            }

            ListView {
                id: programList
                objectName: "programList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.rightMargin: Style.scrollGap
                topMargin: 6
                bottomMargin: 6
                leftMargin: 6
                rightMargin: Style.scrollGutter(programList)
                spacing: 3
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: page.shownPrograms
                ScrollBar.vertical: AppScrollBar {}

                delegate: TableRow {
                    id: row
                    required property var modelData
                    width: programList.width - programList.leftMargin - programList.rightMargin
                    selected: page.selectedId === row.modelData.id
                    live: !!page.session && page.session.openProgramId === row.modelData.id
                    onClicked: page.selectedId = row.modelData.id
                    onDoubleClicked: page.openProgram(row.modelData.id)
                    implicitHeight: page.thumbH + 8

                    TableThumbCell {
                        url: page.session ? page.session.serviceThumbs.programThumbUrl(row.modelData.id,
                                                                                       page.showing)
                                          : ""
                        thumbW: page.thumbW
                        thumbH: page.thumbH
                        imageName: "programThumb"
                    }
                    TableGroove {}
                    TableNameCell {
                        text: String(row.modelData.name)
                        itemCount: Number(row.modelData.itemCount)
                        selected: row.selected
                        live: row.live
                    }
                    TableGroove {}
                    TableTextCell {
                        Layout.preferredWidth: page.zoneW
                        text: String(row.modelData.timeZone).replace(/_/g, " ")
                    }
                    TableGroove {}
                    TableCheckCell {
                        objectName: "programInUse"
                        Layout.preferredWidth: page.inUseW
                        checked: page.inUseIds.has(row.modelData.id)
                    }
                }

                EmptyListNote {
                    visible: programList.count === 0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 14
                    title: page.searching ? qsTr("No matches") : qsTr("No programs yet")
                    hint: page.searching ? qsTr("Nothing found for “%1”.").arg(page.search.trim())
                        : page.editable ? qsTr("Use New to make one.")
                        : qsTr("Programs made on the library's other computers are listed here.")
                }
            }
        }
    }
}
