import QtQuick
import SeventhSlide

// What the keyboard and a screen reader need of a list's row, declared inside
// it and filling it. Space is its ``pressed``; Return goes on to the window.
//
// It holds the keys, never the row: a ListView gives its first row the focus
// itself whenever its model is replaced. The row says ``rowKeys`` (PickRow).
Item {
    id: keys

    /// The WellList the row is in, which says which of its rows has the keys;
    /// null for any other parent, where each row is a stop.
    property WellList well: null
    property string label: ""
    property string detail: ""
    property bool selected: false
    /// The row is a box to tick.
    property bool ticks: false
    property bool ticked: false
    signal pressed()

    /// Tab goes by the row and all in it: another of its well has the keys, or
    /// none (Modals.tabReaches).
    readonly property bool passed: !!keys.well && keys.well.keyRow !== keys.parent

    function _press() {
        if (keys.enabled)
            keys.pressed()
    }

    Accessible.role: keys.ticks ? Accessible.CheckBox : Accessible.ListItem
    Accessible.name: keys.label
    Accessible.description: keys.detail
    Accessible.selectable: !keys.ticks
    Accessible.selected: keys.selected
    Accessible.checkable: keys.ticks
    Accessible.checked: keys.ticked
    Accessible.focusable: !Modals.keysLive
    Accessible.onPressAction: keys._press()
    Accessible.onToggleAction: keys._press()

    anchors.fill: parent
    z: 1
    activeFocusOnTab: Modals.tabReaches(keys)
    Keys.forwardTo: [ring]

    FocusRing {
        id: ring
        spaceOnly: true
        onPressed: keys.pressed()
    }
}
