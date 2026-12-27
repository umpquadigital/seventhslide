import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide
import "../js/ListKeys.js" as ListKeys

// A list that fills a dark well (a WellPane, a ListWell's pane): its rows
// inset 6 and 3 apart, as the Libraries & Profiles wells' are, and its bar a
// gap in from the well's edge, as the Library's is. Give it a model and a
// delegate; a row is the list's width less its margins.
//
// Tab comes to the list once: to the row selected, when it is in sight, or else
// the one the keys were last on, or the first in sight. Up, Down, Home and End
// move between the rows, and Tab goes on to that row's own controls, then past
// the list. A row takes part by its RowKeys (PickRow, TableRow). Rows made again
// under the keys give them back to the same control in the same place.
//
// With no rows it says ``emptyTitle``, and ``emptyHint`` under it, in their
// place, or that nothing matches what they were ``searchedFor``.
//
//   WellPane { WellList { model: rows; delegate: PickRow {} } }
ListView {
    id: list

    /// Why there are no rows; "" to say nothing.
    property string emptyTitle: ""
    /// What to do about it; "" for nothing.
    property string emptyHint: ""
    /// What the rows were searched for; "" for nothing.
    property string searchedFor: ""
    readonly property string _sought: list.searchedFor.trim()
    /// A short well: its emptyTitle sits closer to the top.
    property bool shortWell: false
    /// Off for a well as tall as its rows, which gives the bar's room back
    /// once they fit (AppScrollBar).
    property bool stickyGutter: true

    Layout.fillWidth: true
    Layout.fillHeight: true
    Layout.rightMargin: Style.scrollGap
    topMargin: Style.wellPad
    bottomMargin: Style.wellPad
    leftMargin: Style.wellPad
    rightMargin: Style.scrollGutter(list)
    spacing: Style.listGap
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    // The view's own arrows move its current item, which shows nowhere.
    keyNavigationEnabled: false
    // Rows are made whole as they come into sight: one made ahead is made a
    // piece at a time, and until it is finished it is in the Tab order.
    cacheBuffer: 0
    ScrollBar.vertical: AppScrollBar { stickyGutter: list.stickyGutter }

    /// The row the keys are in, or in a control of; null while they are not.
    readonly property Item keyRow: list._rowOf(list.Window.activeFocusItem)
    readonly property Item _keyItem: list._rowOf(list.Window.activeFocusItem)
                                     ? list.Window.activeFocusItem : null
    /// The focus is the view's own, or a row's, where the view puts it: what
    /// had the keys is gone from under them.
    readonly property bool _fell: {
        const at = list.Window.activeFocusItem
        return !!at && (at === list || (at.parent === list.contentItem && at !== entry))
    }
    /// The row the keys were in last, and the way from it down to what had
    /// them, child by child: empty for the row itself, null when a click put
    /// them there (a press on the row, a cell open for editing).
    property int _keyIndex: -1
    property var _keyPath: null
    property bool _newModel: false

    /// The row ``item`` is in; null for none, and for a row itself.
    function _rowOf(item) {
        let at = item && item.parent !== list.contentItem ? item : null
        while (at && at.parent !== list.contentItem)
            at = at.parent
        return list._keysOf(at) ? at : null
    }
    /// A row's RowKeys; null for none (a header, the entry, no row).
    function _keysOf(row) {
        return row && row.rowKeys ? row.rowKeys : null
    }
    /// Where ``item`` is among its parent's children.
    function _childIndex(item) {
        let i = 0
        for (const child of item.parent.children) {
            if (child === item)
                return i
            ++i
        }
        return -1
    }

    on_KeyItemChanged: {
        if (!list._keyItem)
            return
        list._newModel = false
        const row = list._rowOf(list._keyItem)
        list._keyIndex = list.indexAt(row.x + 1, row.y + 1)
        const path = []
        if (list._keyItem !== list._keysOf(row)) {
            for (let at = list._keyItem; at !== row; at = at.parent)
                path.unshift(list._childIndex(at))
        }
        const typed = list._keyItem instanceof TextInput
        list._keyPath = typed || list._keyItem instanceof MouseArea ? null : path
    }
    on_FellChanged: {
        if (list._fell && list._keyPath)
            Qt.callLater(list._giveBack)
    }
    onModelChanged: list._newModel = list._fell

    /// Give the keys to row ``index``: to its control at ``path``, when it has
    /// one there to take them.
    function _give(index, path) {
        list.positionViewAtIndex(index, ListView.Contain)
        const row = list.itemAtIndex(index)
        const keys = list._keysOf(row)
        if (!keys)
            return
        let at = path && path.length ? row : keys
        for (const child of path ?? [])
            at = at ? at.children[child] : null
        if (!at || !at.visible || !at.enabled)
            at = keys
        at.forceActiveFocus(Qt.TabFocusReason)
    }

    function _giveBack() {
        const remade = list._newModel
        list._newModel = false
        if (!list._fell || !list._keyPath || list.count === 0 || Modals.keysLive)
            return
        list.forceLayout()
        const index = Math.min(list._keyIndex, list.count - 1)
        // A row the wheel took out of sight is not brought back.
        if (index >= 0 && (remade || list.itemAtIndex(index)))
            list._give(index, list._keyPath)
    }

    /// The row Tab comes to.
    function _entryIndex() {
        let first = -1
        for (let i = 0; i < list.count; ++i) {
            const row = list.itemAtIndex(i)
            if (!row || row.y + row.height <= list.contentY || row.y >= list.contentY + list.height)
                continue
            if (list._keysOf(row)?.selected)
                return i
            if (first < 0)
                first = i
        }
        return list._keyIndex >= 0 && list._keyIndex < list.count ? list._keyIndex : first
    }

    Keys.onPressed: function (event) {
        // A cell open for editing keeps its keys, and a row the wheel took
        // away is where they go on from.
        const held = list.keyRow ? !(list._keyItem instanceof TextInput)
                                 : list._fell && !!list._keyPath
        if (!held || !ListKeys.plain(event) || Modals.keysLive)
            return
        // The view says -1 for a row it keeps made far out of sight.
        const here = list.keyRow ? list.indexAt(list.keyRow.x + 1, list.keyRow.y + 1) : -1
        const at = here >= 0 ? here : list._keyIndex
        const to = event.key === Qt.Key_Up ? at - 1
                 : event.key === Qt.Key_Down ? at + 1
                 : event.key === Qt.Key_Home ? 0
                 : event.key === Qt.Key_End ? list.count - 1 : NaN
        if (isNaN(to) || at < 0)
            return
        event.accepted = true
        list._give(Math.max(0, Math.min(to, list.count - 1)), list._keyPath)
    }

    EmptyListNote {
        id: note
        visible: list.count === 0 && note.title.length > 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 14
        topPadding: list.shortWell ? 10 : 40
        spacing: list.shortWell ? 4 : 6
        title: list._sought.length ? qsTr("No matches") : list.emptyTitle
        hint: list._sought.length ? qsTr("Nothing found for “%1”.").arg(list._sought) : list.emptyHint
    }

    // Where Tab finds the list.
    Item {
        id: entry
        activeFocusOnTab: list.count > 0 && (entry.activeFocus || !list.activeFocus) && Modals.tabReaches(list)
        onActiveFocusChanged: {
            if (entry.activeFocus)
                list._give(list._entryIndex(), [])
        }
    }
}
